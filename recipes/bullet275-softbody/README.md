# 现代软体构建使用的 Bullet 2.75

此 recipe 以 `../bullet275/conanfile.py` 为基础，额外清零 `btSparseSdf::Hash` 的完整键对象。64 位结构体在三个 `int` 与指针之间含有填充字节；原实现把未初始化的填充一起散列，导致同一形状与网格位置生成不同键，重复计算距离场并持续分配缓存。

现代版还在构建时修补 `btGjkEpa2.cpp`。x64 使用 Bullet 已有的直接支撑查询，仍按原标志选择有无边距。EPA 优先取回收面，回收链表为空时，已分配的面全部在当前凸包中，按凸包面数取下一个未用槽。这样保留原来的分配顺序与 128 面上限，省去每次穿透求解预先串联全部面槽的操作。补丁只应用于校验过的 2.75 源码，升级依赖时须复核回收顺序、容量和边距分支。

保持距离场采样、插值、接触参数和求解顺序不变。Win7 的原 recipe 与 `profiles/win7-x64.lock` 保留；现代构建使用 `profiles/modern-x64.lock` 和独立 `build/conan-modern` 依赖目录。

先用 `tools/check_win7_bullet_source.py` 验证官方 `bullet-2.75.zip` 并解包至一个新的 staging 目录，再用本目录的 `conanfile.py` 替换 staging 中的 recipe。不要修改已有 Conan 包的头文件或库。

```powershell
python tools/check_win7_bullet_source.py <bullet-2.75.zip> --stage-recipe <新的绝对staging目录>
Copy-Item recipes/bullet275-softbody/conanfile.py <staging目录>/conanfile.py
conan create <staging目录> --profile:host profiles/win7-x64 --profile:build profiles/win7-x64 -c tools.build:jobs=1
conan install . --profile:host profiles/win7-x64 --profile:build profiles/win7-x64 --lockfile profiles/modern-x64.lock --output-folder build/conan-modern --build=missing
cmake --preset modern-x64
cmake --build --preset modern-x64-release --target MikuMikuStudio physics_scene_tests physics_backend_tests pmx21_tests cloth_compute_tests
```

用 `physics_scene_tests.exe <PMM绝对路径>` 检查胶囊与球体、胶囊与盒体的两种输入顺序，涵盖分离、浅接触、深穿透和重复刷新。该专项在同一份库内比较默认和宿主配置。新旧依赖间的独立对照见[穿透求解与接触一致性](../../docs/abi/compute.md#凸体穿透求解与接触一致性)。

现代 `pmx21_tests` 验证实际 Bullet 接触查询的缓存唯一性。`--model <PMX绝对路径> [--gpu|--auto]` 只读加载指定模型，在自有隐藏窗口中报告初始化、物理求解、碰撞类型耗时和缓存条目数；无后缀时使用 CPU。此入口不修改用户模型或设置，不承诺与完整界面的帧率相同。

### 单独复核穿透求解

[epa_checks.cpp](tests/epa_checks.cpp) 需要同时访问构建时的源码和同一包的库。面池实现只在 `btGjkEpa2.cpp` 中可见，因此该专项单独编译，不加入宿主目标。在 x64 开发者 PowerShell 中，从仓库根目录运行以下脚本。将 `$packages` 设成旧版、新版各自的 Conan `Package folder`，并保留构建源目录。`$out` 使用新的 D 盘目录，已有结果文件不会被覆盖。

```powershell
$packages = @('<旧版包路径>', '<新版包路径>')
$out = 'D:\MMD-Next\.local\epa-check'
New-Item -ItemType Directory -Path $out -ErrorAction Stop | Out-Null
$env:TEMP = $out
$env:TMP = $out
for ($i = 0; $i -lt 2; ++$i) {
    $pkg = $packages[$i]
    $src = Join-Path (Split-Path $pkg -Parent) 'b\bullet-src\src'
    cl /nologo /O2 /std:c++17 /MD /EHsc /DWIN32 /D_WINDOWS /DNDEBUG /fp:precise /I"$src" `
        recipes/bullet275-softbody/tests/epa_checks.cpp /Fe:"$out\check$i.exe" /Fo:"$out\check$i.obj" `
        /link /libpath:"$pkg\lib" BulletCollision.lib LinearMath.lib
    if ($LASTEXITCODE) { throw '编译失败' }
    & "$out\check$i.exe" "$out\check$i.bin"
    if ($LASTEXITCODE) { throw '面池或查询检查失败' }
}
if ((Get-FileHash "$out\check0.bin").Hash -ne (Get-FileHash "$out\check1.bin").Hash) {
    throw '穿透或距离查询结果不同'
}
```

两轮分别检查面槽回收顺序、退化面回滚和容量上限，再比较 4,096 组变换下两种边距模式的穿透查询及距离查询。比较状态、返回值和有效的接触位置、法线及距离，忽略向量填充字节。
