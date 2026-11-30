# 同步 D3D9 验证上下文 1.0

`mms.render.dx9.validation-context` 提供 `MmsDx9ValidationContextApiV1`。DX9 与原生 DX12 都可查询，接口不触发 DX9 绘制或切换后端，也不创建新设备。函数表、请求和回调负载都使用当前 1.0；不支持其他 major/minor。

将请求头初始化为 `{sizeof(request),1,0}`，`reserved=0`，来源填 `MMS_DX9_VALIDATION_SOURCE_CURRENT_DEVICE`。`expectedDeviceGeneration=0` 接受当下有效设备；非零值必须等于实际 D3D9 generation，否则返回 `MMS_E_STALE`，不执行回调。调用 `run` 时，宿主在所属 UI/渲染线程同步调用插件的元数据回调。

回调中的 `device` 是宿主现有 `app->Renderer()->device`，`stockEffect` 是其实际标准效果或尚未存在时的空指针，二者借用至回调返回。宿主不为满足前置条件创建替代效果或开启自阴影。具体需要标准效果继承的操作须核对可空条件，不能规定全部 MME 元数据处理都需要非空标准效果。`viewport` 是入口实际设备读数，generation 是宿主 D3D9 生命周期代际。不要保留这些借用指针或修改标准效果参数。自行创建的验证资源必须遵循设备丢失和代际寿命。

当前唯一来源只声明入口**实际物理设备状态**。它不声明已经准备了某个材质、场景载体或另一绘制通道的完整基态。未实现或未知来源返回 `MMS_E_NOT_READY`，不得用默认值、sampler kind 或裸地址代替。完整 sampler kind8/9 保持原有契约。

宿主在进入回调前保存完整 `D3DSBT_ALL` state block、设备支持的 RT0–3、depth surface、viewport 及 FVF/vertex declaration，回调返回失败或抛出 C++ 异常时也恢复。先恢复表面再应用状态块，显式恢复 FVF/declaration，最后再次恢复入口 viewport。状态恢复不回滚资源内容。恢复失败返回 `MMS_E_FAILED`，不能把它报告为验证成功；回调期间设备被标记失效或代际/设备/标准效果发生变化返回 `MMS_E_STALE`。

回调仅用于效果/资源元数据和 Validate 等操作。禁止 `BeginScene`、`Draw*`、`Present`、`Clear`，也禁止通过 `Update*`、`StretchRect` 或写入 Lock 修改宿主已有资源的内容。允许装载器向插件自己新建的验证资源上传数据，资源仍须在设备重置前释放。不得在内部泵 UI 消息或发起设备重置、项目更换。接口不会运行 SAS 脚本、执行效果 pass 或改变宿主初始 sampler。不要把本步接口当作全量 MME 选表实现。

错误边界：空请求/回调、请求太小或 reserved 非零返回 `MMS_E_ARGUMENT`；错误线程返回 `MMS_E_THREAD`；major!=1 或 minor!=0 返回 `MMS_E_VERSION`；设备丢失、关闭、实际设备/viewport 不可用或未接宿主提供器返回 `MMS_E_NOT_READY`；验证回调中嵌套调用返回 `MMS_E_BUSY`。回调正常返回的失败码在恢复成功后原样返回；`std::bad_alloc` 转成 `MMS_E_MEMORY`，`std::invalid_argument` 转成 `MMS_E_ARGUMENT`，其他普通 C++ 异常转成 `MMS_E_FAILED`，随后仍恢复设备状态。不保证恢复访问无效内存造成的进程异常。函数表只在该插件实例有效且未停止期间使用；借用的 context 记录和 COM 指针不得跨回调保存。
