"""Inventory every C++ declaration in the reference, including disabled branches.

Requires tree-sitter==0.26.1 and tree-sitter-cpp==0.23.4. This is a syntax
inventory, not a claim that declarations have compatible runtime semantics.
"""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import sys


def normalize(raw):
    # Preserve byte offsets and newlines so every item links to the reference.
    def blank(match):
        return re.sub(rb"[^\r\n]", b" ", match[0])
    result = re.sub(rb"(?m)^[ \t]*#[^\r\n]*", blank, raw)
    result = re.sub(rb"\b(MMD_DLL_FUNC_API|MMD_PLUGIN_API|__vectorcall|__stdcall|__cdecl|__thiscall|WINAPI|CALLBACK)\b", blank, result)
    result = re.sub(rb"\bCONST\b", b"const", result)
    # Tree-sitter does not parse MSVC's nested offsetof member designators.
    # Keep assertion nodes and their original source spans, but replace their
    # expressions for parsing. Their truth is established by MSVC, not here.
    def assertion(match):
        value = bytearray(blank(match))
        prefix = match[0].index(b"(") + 1
        value[:prefix] = match[0][:prefix]
        for i in range(prefix, len(value) - 2):
            if value[i] not in b"\r\n":
                value[i] = ord("0")
                break
        value[-2:] = b");"
        return bytes(value)
    result = re.sub(rb"\bstatic_assert\s*\([\s\S]*?\);", assertion, result)
    # Work around the grammar's missing name for this valid anonymous enum.
    result = result.replace(b"enum : unsigned char", b"enum _:unsigned char")
    assert len(result) == len(raw)
    return result


def conditions(raw):
    stack, result = [], {}
    for line, text in enumerate(raw.decode("utf-8-sig").splitlines(), 1):
        match = re.match(r"\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)", text)
        if match:
            directive, expression = match.groups()
            if directive in {"if", "ifdef", "ifndef"}:
                stack.append([f"#{directive} {expression.strip()}"])
            elif directive in {"else", "elif"}:
                stack[-1].append(f"#{directive} {expression.strip()}".strip())
            elif directive == "endif":
                stack.pop()
        result[line] = [" / ".join(branch) for branch in stack]
    if stack:
        raise ValueError("Unbalanced preprocessor conditionals")
    return result


def inventory(raw):
    from tree_sitter import Language, Parser
    import tree_sitter_cpp
    parsed = normalize(raw)
    tree = Parser(Language(tree_sitter_cpp.language())).parse(parsed)
    def walk(node):
        yield node
        for child in node.named_children:
            yield from walk(child)
    errors = [node for node in walk(tree.root_node) if node.type == "ERROR" or node.is_missing]
    if errors:
        details = [f"{node.start_point.row + 1}:{node.start_point.column + 1} {node.type}" for node in errors]
        raise ValueError("Unparsed reference syntax: " + ", ".join(details))
    branches = conditions(raw)
    items = []
    def text(node):
        return raw[node.start_byte:node.end_byte].decode("utf-8") if node else ""
    def name(node):
        if node is None:
            return ""
        if node.type in {"identifier", "field_identifier", "type_identifier", "destructor_name", "operator_name", "qualified_identifier"}:
            return text(node).strip()
        nested = node.child_by_field_name("declarator")
        if nested:
            return name(nested)
        for child in node.named_children:
            if child.type not in {"parameter_list", "type_qualifier", "attribute_specifier"}:
                found = name(child)
                if found:
                    return found
        return ""
    def is_function(declarator):
        # A pointer-to-function variable contains a function_declarator too.
        # The operator closest to the name distinguishes it from a function
        # returning a pointer (including a pointer-to-function return type).
        operators = []
        current = declarator
        while current:
            if current.type in {"function_declarator", "pointer_declarator", "reference_declarator", "array_declarator"}:
                operators.append(current.type)
            nested = current.child_by_field_name("declarator")
            if nested is None and current.type == "parenthesized_declarator":
                nested = next(iter(current.named_children), None)
            current = nested
        return bool(operators) and operators[-1] == "function_declarator"
    def scope(node):
        parts = []
        parent = node.parent
        while parent:
            if parent.type in {"namespace_definition", "struct_specifier", "class_specifier", "union_specifier", "enum_specifier"}:
                label = text(parent.child_by_field_name("name")).strip()
                if not label:
                    label = f"(anonymous@{parent.start_point.row + 1})"
                parts.append(label)
            parent = parent.parent
        return "::".join(reversed(parts))
    def add(node, kind, label):
        if not label:
            raise ValueError(f"Unnamed {kind} at reference line {node.start_point.row + 1}")
        qualified = "::".join(part for part in (scope(node), label) if part)
        declaration = text(node)
        signature = re.sub(r"\s+", " ", declaration).strip()
        # Overloads are separate obligations, even when names match.
        identity = f"{kind}:{qualified}:{hashlib.sha256(signature.encode()).hexdigest()[:12]}"
        if kind == "局部导入声明":
            identity += f":{node.start_point.row + 1}"
        items.append({"id": identity, "kind": kind, "name": qualified,
                      "line": node.start_point.row + 1, "end_line": node.end_point.row + 1,
                      "declaration": declaration, "conditions": branches[node.start_point.row + 1],
                      "status": "待核查", "layout_evidence": [], "runtime_evidence": []})
    for node in walk(tree.root_node):
        # Local variables and statements are implementation details, not API.
        parent = node.parent
        local = False
        while parent:
            if parent.type == "compound_statement":
                local = True
                break
            parent = parent.parent
        prefix = node.start_byte
        while prefix and parsed[prefix - 1] in b" \t\r\n":
            prefix -= 1
        imported_local = local and node.type == "declaration" and b"MMD_DLL_FUNC_API" in raw[prefix:node.end_byte]
        if local and not imported_local:
            continue
        if node.type in {"struct_specifier", "class_specifier", "union_specifier", "enum_specifier"}:
            if node.child_by_field_name("body"):
                label = text(node.child_by_field_name("name")).strip() or f"(anonymous@{node.start_point.row + 1})"
                add(node, "类型", label)
            else:
                add(node, "类型前置声明", text(node.child_by_field_name("name")))
        elif node.type in {"declaration", "field_declaration", "function_definition"}:
            for declarator in node.children_by_field_name("declarator"):
                function = is_function(declarator)
                is_virtual = any(child.type == "virtual" for child in node.children)
                kind = "局部导入声明" if imported_local else "虚函数回调" if function and is_virtual else "函数" if function else "字段" if node.type == "field_declaration" else "常量或变量"
                add(node, kind, name(declarator))
        elif node.type == "type_definition":
            for declarator in node.children_by_field_name("declarator"):
                add(node, "别名", name(declarator))
        elif node.type in {"alias_declaration", "namespace_alias_definition"}:
            add(node, "别名", text(node.child_by_field_name("name")))
        elif node.type == "enumerator":
            add(node, "枚举值", text(node.child_by_field_name("name")))
        elif node.type == "static_assert_declaration":
            add(node, "布局断言", f"static_assert@{node.start_point.row + 1}")
    # Packing and declaration macros are part of the ABI contract too. Keep
    # each definition occurrence and branch, including duplicate definitions.
    for line, source in enumerate(raw.decode("utf-8-sig").splitlines(), 1):
        match = re.match(r"\s*#\s*(define|undef|pragma)\b(.*)", source)
        if not match:
            continue
        directive, value = match.groups()
        if directive == "pragma" and not value.lstrip().startswith("pack"):
            continue
        label = value.strip().split(maxsplit=1)[0]
        items.append({"id": f"预处理契约:{directive}:{label}:{line}",
                      "kind": "预处理契约", "name": f"#{directive} {label}",
                      "line": line, "end_line": line, "declaration": source.strip(),
                      "conditions": branches[line], "status": "待核查",
                      "layout_evidence": [], "runtime_evidence": []})
    ids = [item["id"] for item in items]
    if len(ids) != len(set(ids)):
        raise ValueError("Duplicate contract identity; declarations must not be silently merged")
    return items


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("header", type=Path)
    parser.add_argument("--deps", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--status", type=Path)
    args = parser.parse_args()
    if args.deps:
        sys.path.insert(0, str(args.deps.resolve()))
    raw = args.header.read_bytes()
    items = inventory(raw)
    overrides = json.loads(args.status.read_text(encoding="utf-8")) if args.status else {}
    apply_status(items, overrides)
    report = {"schema_version": 1, "reference": args.header.name,
              "reference_sha256": hashlib.sha256(raw).hexdigest(),
              "scope": "全部预处理分支；声明、数据成员和虚函数逐项列出；布局证据不等于运行语义兼容",
              "limitations": ["这是逐声明审计清单，不是适配完成报告；各类数量不能换算为运行兼容百分比。",
                              "虚函数声明顺序不等于 MSVC 虚表槽位，重载槽位须由独立编译夹具验证。",
                              "原生固定地址入口、受控写回、指针生命周期、完整渲染和消息回调仍需逐项实现与验证。",
                              "未验证项保持待核查；未实现字段填零、仅总大小相同、单个插件通过均不算完成。"],
              "counts_by_kind": dict(Counter(item["kind"] for item in items)),
              "counts_by_status": dict(Counter(item["status"] for item in items)), "items": items}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({key: value for key, value in report.items() if key != "items"}, ensure_ascii=False))


def apply_status(items, overrides):
    # IDs, rather than names, prevent marking untested overloads as supported.
    ids = {item["id"] for item in items}
    if set(overrides) - ids:
        raise ValueError(f"Stale status entries: {set(overrides) - ids}")
    for item in items:
        change = overrides.get(item["id"], {})
        if set(change) - {"status", "layout_evidence", "runtime_evidence", "notes"}:
            raise ValueError("Status entries must not alter the reference contract")
        if change.get("status") == "已验证" and not change.get("runtime_evidence"):
            raise ValueError("Layout alone does not verify runtime compatibility")
        item.update(change)


if __name__ == "__main__":
    main()
