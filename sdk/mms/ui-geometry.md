# 组件几何与坐标转换

在 UI 线程查询 [`mms.ui.geometry` 1.0](include/mms/ui_geometry.h)。服务读取宿主最近一次成功发布的几何，无需访问窗口、调用命令或触发重排。它复用组件目录和刷新服务的实例身份。查询权限不包含写入、绘制、输入捕获或焦点转移。

## 从目录到局部坐标

用目录里的稳定 ID 调用 `resolve`，或者直接使用 `MmsUiCatalogEntryV1.target`。目标引用含元素句柄、实例代次和工程代次。不要存储 HWND、标题或枚举下标作为持久身份。

| 主窗口稳定 ID | 对应区域 |
| --- | --- |
| `mms.catalog.main.hotspot.timeline.ruler` | 可点击的帧号带 |
| `mms.catalog.main.hotspot.timeline.grid` | 时间轴关键帧网格 |
| `mms.catalog.main.hotspot.timeline.tracks` | 轨道名称列 |
| `mms.catalog.main.hotspot.interpolation.curve` | 底部插值曲线绘制与输入区域 |

在一次绘制和相关命中测试中共用一个快照。首次获取传入修订号 0，复核已知布局时传入该目标前次的 `geometryRevision`。插件注册的呈现沿用刷新目标的几何修订号。原生观察项使用各自的修订号。目录修订号和布局树修订号都不能代替目标修订号。

```cpp
#include <mms/ui_geometry.h>

MmsResult GridPoint(const MmsHostV1& host, MmsUiGeometryPointV1 pixel,
                    MmsUiGeometryPointV1& local) {
    MmsUiGeometryApiV1 api{};
    constexpr char service[] = MMS_UI_GEOMETRY_SERVICE;
    if (auto r = host.queryService(host.context, {service, sizeof(service)-1},
                                  1, 0, sizeof(api), &api)) return r;
    constexpr char grid[] = "mms.catalog.main.hotspot.timeline.grid";
    MmsUiTargetRefV1 ref{{sizeof(ref), 1, 0}};
    if (auto r = api.resolve(api.context, {grid, sizeof(grid)-1}, &ref)) return r;
    MmsUiGeometrySnapshotV1 view{{sizeof(view), 1, 0}};
    if (auto r = api.acquire(api.context, &ref, 0, &view)) return r;
    MmsUiGeometryPointV1 point{};
    auto result = api.mapPoints(api.context, view.handle, MMS_UI_GEOMETRY_CLIENT_PX,
                                MMS_UI_GEOMETRY_LOCAL_DIP, &pixel, 1, &point);
    const auto released = api.releaseSnapshot(api.context, view.handle);
    if (result) return result;
    if (released) return released;
    if (point.x < 0 || point.y < 0 ||
        point.x >= view.widthDip || point.y >= view.heightDip) return MMS_E_NOT_FOUND;
    local = point;
    return MMS_OK;
}
```

高频输入可复用查询到的表和当前快照。每次 `mapPoints` 都复核目标，单次接受 1 至 4096 个有限点，支持完全原地转换。部分重叠、非有限值、溢出和失效请求不会写入任何结果。局部边界为左闭右开、上闭下开。捕获期间允许负坐标和越界点，应用自行判断命中。

| 空间 | 含义 |
| --- | --- |
| `MMS_UI_GEOMETRY_LOCAL_DIP` | 以组件左上角为原点，按 `targetDpi` 换算 |
| `MMS_UI_GEOMETRY_CLIENT_DIP` | 以主窗口客户区左上角为原点，按 `clientDpi` 换算 |
| `MMS_UI_GEOMETRY_CLIENT_PX` | 主窗口客户区像素，可直接对照 `originPx` |

应用内缩放已体现在几何中。不要再乘一次缩放率。坐标转换只提供组件内位置，帧号、轨道、曲线控制点及遮挡裁剪须由具体操作规则解释。

## 失效与释放

- 隐藏、尚未发布或零面积的目标申请快照返回 `MMS_E_NOT_READY`。菜单和未绑定到主客户区的浮窗局部空间返回 `MMS_E_UNSUPPORTED`。
- 实例更换、工程切换、几何过期时丢弃旧操作并重新解析。已返回 `MMS_E_STALE` 的租约不能再次用于映射。
- 使用原插件实例的 `releaseSnapshot` 释放几何租约，失效和停用期间也要释放。几何和目录共用数量与存储预算，各自的释放接口只接受本服务的句柄。
- 快照内的尺寸和坐标按值复制。后台可以读取复制值，所有服务调用都必须回到 UI 线程。
