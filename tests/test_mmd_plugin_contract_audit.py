"""Regression checks for the full-header contract inventory, not the adapter."""
import importlib.util
from pathlib import Path
import sys
import unittest


if "--deps" in sys.argv:
    index = sys.argv.index("--deps")
    sys.path.insert(0, str(Path(sys.argv[index + 1]).resolve()))
    del sys.argv[index:index + 2]
spec = importlib.util.spec_from_file_location(
    "contract_audit", Path(__file__).resolve().parents[1] / "tools/audit_mmd_plugin_contract.py")
audit = importlib.util.module_from_spec(spec)
spec.loader.exec_module(audit)


class ContractInventoryTests(unittest.TestCase):
    def test_disabled_branches_and_aliases(self):
        items = audit.inventory(b"""
#ifdef OPTIONAL
typedef int Value, Other;
typedef void (*Callback)(int);
#else
using Value = float;
#endif
""")
        self.assertEqual(len(items), 4)
        self.assertTrue(all(item["kind"] == "别名" for item in items))
        self.assertIn("#else", items[-1]["conditions"][0])
        self.assertNotEqual(items[0]["id"], items[-1]["id"])

    def test_members_functions_and_overloads(self):
        items = audit.inventory(b"""
namespace example {
struct Record {
 int a, b;
 void (*callback)(int);
 int* function(int);
 virtual void event(int) {}
 virtual void event(float) {}
 struct Nested { int value; } nested;
 void body() { int local; struct Local { int hidden; }; }
};
}
""")
        by_name = {item["name"]: item for item in items}
        self.assertEqual(by_name["example::Record::callback"]["kind"], "字段")
        self.assertEqual(by_name["example::Record::function"]["kind"], "函数")
        self.assertIn("example::Record::Nested::value", by_name)
        self.assertIn("example::Record::nested", by_name)
        self.assertIn("example::Record::a", by_name)
        self.assertIn("example::Record::b", by_name)
        self.assertFalse(any("local" in name or "hidden" in name for name in by_name))
        events = [item for item in items if item["name"] == "example::Record::event"]
        self.assertEqual(len(events), 2)
        self.assertNotEqual(events[0]["id"], events[1]["id"])
        self.assertTrue(all(item["kind"] == "虚函数回调" for item in events))

    def test_local_import_and_original_assertions_are_retained(self):
        source = b"""namespace example {
struct Record {
 void body() {
  MMD_DLL_FUNC_API void* RewriteFunction(const char*);
 }
};
static_assert(
 offsetof(Record, value[2]) == 12, "layout");
}
"""
        normalized = audit.normalize(source)
        self.assertEqual(len(source), len(normalized))
        self.assertEqual([i for i, ch in enumerate(source) if ch == 10],
                         [i for i, ch in enumerate(normalized) if ch == 10])
        items = audit.inventory(source)
        imports = [item for item in items if item["kind"] == "局部导入声明"]
        assertions = [item for item in items if item["kind"] == "布局断言"]
        self.assertEqual(len(imports), 1)
        self.assertEqual(len(assertions), 1)
        self.assertIn("value[2]", assertions[0]["declaration"])
        self.assertEqual(assertions[0]["line"], 7)

    def test_anonymous_enum_and_packing(self):
        items = audit.inventory(b"""
#pragma pack(push, 1)
#define CONTRACT __declspec(dllexport)
enum : unsigned char { A, B };
#pragma pack(pop)
""")
        self.assertEqual(sum(item["kind"] == "枚举值" for item in items), 2)
        self.assertEqual(sum(item["kind"] == "预处理契约" for item in items), 3)

    def test_invalid_syntax_fails_instead_of_silently_dropping_members(self):
        with self.assertRaisesRegex(ValueError, "Unparsed reference syntax"):
            audit.inventory(b"struct Broken { int value @; };")

    def test_status_cannot_verify_other_overloads_or_rewrite_contract(self):
        items = audit.inventory(b"void call(int); void call(float);")
        first = items[0]["id"]
        audit.apply_status(items, {first: {"status": "已验证", "runtime_evidence": ["test"]}})
        self.assertEqual(items[1]["status"], "待核查")
        with self.assertRaisesRegex(ValueError, "Stale status"):
            audit.apply_status(items, {"call": {"status": "已验证"}})
        with self.assertRaisesRegex(ValueError, "Layout alone"):
            audit.apply_status(items, {first: {"status": "已验证", "layout_evidence": ["offset"]}})
        with self.assertRaisesRegex(ValueError, "alter the reference"):
            audit.apply_status(items, {first: {"declaration": "void forged();"}})


if __name__ == "__main__":
    unittest.main()
