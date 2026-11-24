# PMM 无效保存探针的 Capture 重载修复

日期：2026-11-24。基线：`114b3a8`（`abi` 分支）。本批只修测试探针，不改生产源码。

## 问题

`6f6037f` 新增 `StorageStore::Capture(StoredRecords&, StorageSaveBatch*)` 作为带收据的保存入口，生产保存路径 `ProjectSave` 改为调用 `Storage().Capture(records, destination ? &batch : nullptr)`；单参数 `Capture(StoredRecords&)` 只保留为转发包装。[pmm_invalid_save_checks.hpp](../../tests/pmm_invalid_save_checks.hpp) 仍以 `auto method = &plugins::StorageStore::Capture;` 取成员地址，两个重载使 `auto` 推导失败（C3535/C2338），`pmm_project_settings_tests` 从该提交起无法重建。

探针的语义也随之失效：它声明并转发的是单参数签名。即使编译通过，生产保存直接调用二参数重载，捕获计数不会增加，`--save-boundaries` 里的「有效保存恰好到达一次序列化捕获」断言也会失败。

## 修复

- 探针函数指针类型改为 `MmsResult(__fastcall*)(StorageStore*, StoredRecords&, StorageSaveBatch*)`，观察函数带 `batch` 参数原样转发。
- 成员地址用具体重载的显式转换消歧，指向二参数版本；单参数包装只是转发，因此生产保存与任何单参数调用都被同一次观察覆盖。
- `static_assert(sizeof(method) == sizeof(void*))` 的单继承前提不变。原始兼容配置仍不编译该探针（`#if !MMD_ORIGINAL_PROFILE`）。

## 验收

- `MSBuild build/modern/pmm_project_settings_tests.vcxproj /p:Configuration=Release /p:Platform=x64` 成功（不再需要临时消歧）。
- `pmm_project_settings_tests.exe --save-boundaries <新目录>` 通过：三种语言的无效保存各自只弹一个实际 PMM 错误框，工程与插件侧车字节保持；探针的「有效保存捕获 1 次、无效保存 0 次」断言通过。
- `pmm_project_settings_tests.exe --batch-bone-numeric <新目录>` 通过，确认同一夹具的批量数值输入与 PMM 重开不受影响。

## 尚未覆盖

- 未运行该目标的完整默认套件，只跑 `--save-boundaries` 与 `--batch-bone-numeric` 两个受影响模式。
