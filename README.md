# STP Viewer

**在 macOS 和 Windows 上离线查看、测量和分享 STEP 模型。**

打开 `.stp` 或 `.step` 文件，检查零件和装配，生成四视图图纸、Excel 物料清单（BOM）或可在浏览器中打开的交互式 HTML。应用采用中文界面，所有模型均在本机处理，无需上传，源文件保持不变。

**View, measure and share STEP models offline on macOS and Windows.**

Open a `.stp` or `.step` file to inspect parts and assemblies, create four-view drawings, export an Excel bill of materials (BOM) or share an interactive HTML file. The desktop interface is in Chinese. All processing happens locally, with no model uploads or changes to the original file.

[V1.2.00 发布说明 / Release notes](https://github.com/Xiaoyang899/STPViewer/releases/tag/v1.2.00) · [快速开始 / Quick start](doc/quick-start-v1.2.00.md) · [问题反馈 / Issues](https://github.com/Xiaoyang899/STPViewer/issues)

## 下载与平台 / Downloads and platforms

| 平台 / Platform | 下载 / Download | 启动 / Launch |
| --- | --- | --- |
| macOS · Apple Silicon | [arm64 ZIP](https://github.com/Xiaoyang899/STPViewer/releases/download/v1.2.00/STPViewer-1.2.00-macos-arm64.zip) | 完整解压后打开 `STPViewer.app`。<br>Extract the ZIP and open `STPViewer.app`. |
| Windows · x64 | [单文件 EXE / Portable EXE](https://github.com/Xiaoyang899/STPViewer/releases/download/v1.2.00/STPViewer-1.2.00-NavyGold-Windows-x64-Portable.exe) | 双击运行。<br>Double-click the EXE to launch. |
| Windows · x64 | [便携包 / ZIP](https://github.com/Xiaoyang899/STPViewer/releases/download/v1.2.00/STPViewer-1.2.00-NavyGold-Windows-x64.zip) | 解压到新目录，运行 `STPViewer-NavyGold.exe`。<br>Extract to a new folder and run `STPViewer-NavyGold.exe`. |

[源码包 / Source ZIP](https://github.com/Xiaoyang899/STPViewer/releases/download/v1.2.00/STPViewer-1.2.00-source.zip) · [SHA-256 校验文件 / Checksums](https://github.com/Xiaoyang899/STPViewer/releases/download/v1.2.00/SHA256SUMS.txt)

Windows ZIP 用户可运行 `Create-NavyGold-Desktop-Shortcut.cmd`，为新版蓝金图标创建桌面快捷方式。  
If you use the Windows ZIP, run `Create-NavyGold-Desktop-Shortcut.cmd` to create a desktop shortcut with the new navy-and-gold icon.

![模型测量与三维标注 / Measurements and annotations in the 3D view](doc/screenshots/measurement.png)

## V1.2.00 新功能 / What's new in V1.2.00

| 功能 / Feature | 中文 | English |
| --- | --- | --- |
| 视图对齐与隔离<br>Views and isolation | 点击左下角立方体对齐标准视图。在装配树或三维视口右击多选对象即可隔离。 | Click a face of the view cube to align the camera. Right-click a selection in the tree or viewport to isolate it. |
| 四视图图纸<br>Four-view drawings | 按第三角法排列，上排为顶视图和等轴视图，下排为正视图和右侧视图。可缩放预览、编辑标题栏、调整比例和隐藏线，导出 PDF 或 DXF。 | The third-angle layout places the top and isometric views above the front and right views. Zoom the preview, edit the title block, adjust the scale and hidden lines, then export PDF or DXF. |
| 总成明细表<br>Assembly BOM | A3 至 A0 自动选幅，四图排在一级 BOM 左侧。长名称自动换行，明细超过 11 项时增加续页。 | Sheets scale up from A3 to A0 as needed. All views stay to the left of the first-level BOM. Long names wrap and extra rows continue on the next sheet after 11 items. |
| 离线审阅<br>Offline review | 将装配树、几何和查看器压缩到一个 HTML 文件。接收人可离线旋转、剖切、测量、查看 BOM 并另存审阅副本。可选附 PDF 和 DXF。 | Share one compressed HTML file containing the model, tree and viewer. Recipients can rotate, section, measure, inspect the BOM and save a review copy offline. PDF and DXF attachments are optional. |
| 连续路径与线束估长<br>Paths and harnesses | 依次选取顶点或面上点，读取分段长度与总长。输入中心线弯曲半径，估算线束走线长度。 | Pick vertices or points on faces in sequence to see segment lengths and the total. Enter a centerline bend radius to estimate the harness length. |

## 快速上手 / Getting started

| 步骤 / Step | 中文 | English |
| --- | --- | --- |
| 1 · 打开 / Open | 点击“打开”或拖入一个或多个 STEP 文件。也可以从[示例模型](samples/README.md)开始。 | Click **打开** (Open) or drop one or more STEP files into the window. You can also try the [sample models](samples/README.md). |
| 2 · 查看 / Inspect | 在树或视口中选择零件。右侧查看工程信息和 PMI，底部控制爆炸、透明度与剖切。 | Select a part in the tree or viewport. Inspect properties and PMI on the right. Use the bottom controls for exploded views, opacity and sections. |
| 3 · 测量 / Measure | 点击“测量”，选择“测量对象”“测量之间”或“连续路径”，按提示拾取对象。“测量记录”自动保存本次会话的结果。 | Open **测量** (Measure). Choose **测量对象** (one object), **测量之间** (between objects) or **连续路径** (path). Follow the prompts. Results appear under **测量记录** (History). |
| 4 · 导出 / Export | 打开“图纸与导出”。四视图默认使用当前可见部分，HTML 默认使用整个活动模型。也可导出 Excel BOM、拆分零件或另存装配。 | Open **图纸与导出** (Drawings and Export). Drawings default to visible parts. HTML defaults to the entire active model. You can also export an Excel BOM, split parts or save a copy of the assembly. |

**鼠标与键盘**　左键拖动旋转，右键拖动平移，滚轮缩放，双击或按 `F` 适配窗口。多选时按住 Windows 的 `Ctrl` 或 Mac 的 `⌘`。测量拾取前请关闭抓手。

**Mouse and keyboard**　Drag with the left button to rotate or the right button to pan. Scroll to zoom. Double-click or press `F` to fit the model. Hold `Ctrl` on Windows or `⌘` on Mac to select multiple items. Turn off the grab tool before picking measurement points.

## 主要功能 / Features

### 装配与显示 / Assemblies and display

- **三维查看**　切换正交、透视或标准视图，调整显示精度、背景颜色、显隐和透明度。背景设置在下次启动时保留。  
  **3D views**　Switch between orthographic, perspective and standard views. Adjust display quality, visibility, opacity and the background color. The app remembers your background preference.
- **爆炸与抓手**　可展开总装或子装配。右下角的抓手可拖动单个实例，全屏时也能使用。退出全屏后保留临时摆放，可随时复位。  
  **Explode and grab**　Explode an assembly or subassembly. Use the lower-right grab tool to move an individual instance, even in full screen. Temporary positions survive a full-screen toggle and can be reset.
- **位置与颜色**　通过“编辑 → 移动 / 旋转”按毫米平移或按角度旋转。可预览、应用、撤销和重做。支持按 BOM 名称随机配色、单个零件和单面着色。用“另存 STEP”保存已应用的位置和颜色。  
  **Placement and color**　Use **编辑 → 移动 / 旋转** (Edit → Move / Rotate) to translate in millimeters or rotate in degrees. Preview, apply, undo or redo changes. Assign random colors by BOM name or color a part or face. Use **另存 STEP** (Save STEP As) to preserve applied placements and colors.

### 测量与工程信息 / Measurements and engineering data

- **几何与质量**　读取点坐标、长度、半径、直径、面积、体积和体积中心。质量和质心需要有效密度，缺失的材料与密度可在当前会话补填。  
  **Geometry and mass**　Read coordinates, lengths, radii, diameters, areas, volumes and volume centroids. Mass and center of mass require a valid density. Supply missing materials and densities for the current session.
- **距离与角度**　测量点、边、面、实体、零件及装配之间的最小距离，查看最近点与 ΔX、ΔY、ΔZ。按切线、法线或特征轴测量 0–90° 夹角。  
  **Distances and angles**　Find the minimum distance between points, edges, faces, solids, parts and assemblies. Inspect the closest points and ΔX, ΔY and ΔZ. Measure the smaller angle (0–90°) between tangents, normals or feature axes.
- **圆心与参考轴**　可拾取圆心、圆弧中心及圆柱、圆锥等特征轴。两个对象可分别选择是否将直边或平面无限延伸。参考轴始终按无限长计算。  
  **Centers and axes**　Pick circle and arc centers or feature axes such as those of cylinders and cones. Extend a straight edge or planar face independently for either object. Reference axes are treated as infinite.
- **测量记录**　按文件分别记录，可复制、隐藏标注、删除和清空。默认使用原始装配位置，也可测量当前显示位置。结果默认显示三位小数，最多六位。  
  **Measurement history**　Copy results, hide annotations, delete entries or clear each file’s history. Measure at the original assembly positions by default or use displayed positions. Results use three decimal places by default, up to six.
- **工程属性与 PMI**　查看名称、编号、实例数量、包围盒和材料。检查 STEP 中可识别的产品制造信息（PMI）、标注及关联诊断。  
  **Properties and PMI**　Inspect names, part numbers, instance counts, bounding boxes and materials. Review supported product and manufacturing information (PMI), annotations and association diagnostics.
- **Excel 与 STEP**　Excel 工作簿包含四张表，默认打开可展开的装配树，保留层级编号及实例路径。拆分导出按勾选范围保存原始叶级零件定义，附清单与诊断。  
  **Excel and STEP**　The four-sheet Excel workbook opens on an expandable assembly tree with hierarchy numbers and instance paths. Split export writes the original leaf part definitions for checked instances, along with a manifest and diagnostics.

## 使用边界 / Limitations

- 桌面端的测量记录、补填属性和临时摆放随文件会话结束而清空。网页的网格拾点是近似测量。网页中移动零件后，附带的正式图纸仍对应导出时的状态。  
  Desktop measurements, manually entered properties and temporary positions are cleared when the file is closed or reloaded. Web measurements from mesh picks are approximate. Attached drawings retain the assembly state at export even if parts are moved in the browser.
- PMI 读取取决于源文件和 OCCT 的支持范围。拆分时发现的缺失或语义变化会写入诊断。几何 BOM 反映 STEP 的定义与实例结构，无法自动还原企业工程物料清单（EBOM）。  
  PMI coverage depends on the source file and OCCT support. Split export reports detected omissions and semantic changes. The BOM reflects STEP definitions and instances and cannot reconstruct a company’s engineering BOM automatically.
- 体积和中心计算适用于有效封闭实体。装配按实例累加，重叠体积会重复计入。暂不支持跨文件测量、测量记录导出为 CSV 或手动输入测量坐标。  
  Volume and centroid calculations require valid closed solids. Assembly totals sum instances, so overlapping volumes count more than once. Cross-file measurements, CSV export of measurement history and manual coordinate entry are unavailable.
- macOS 包使用临时签名，未经 Apple 公证。Windows 包未签名，已在 Windows 11 ARM64 虚拟机中以 x64 仿真运行。超大装配、最低系统版本及不同 CAD 导出组合仍需进一步验证。  
  The macOS package is ad-hoc signed and has no Apple notarization. The unsigned Windows package was tested under x64 emulation in a Windows 11 ARM64 VM. Very large assemblies, minimum OS versions and combinations of CAD exporters need further testing.

## 从源码构建 / Build from source

项目基于 [Mayo v0.10.0](https://github.com/fougue/mayo/tree/v0.10.0)，使用 Qt **6.8.3**、Open CASCADE Technology（OCCT）**7.9.3** 和 libxlsxwriter **1.2.4**。首次下载依赖需联网，构建完成后可离线使用。参见[依赖版本与校验值](scripts/dependencies.lock.json)。

STP Viewer is based on Mayo v0.10.0 and uses Qt **6.8.3**, Open CASCADE Technology (OCCT) **7.9.3** and libxlsxwriter **1.2.4**. The initial dependency download requires an internet connection. The application runs offline. See the [dependency versions and checksums](scripts/dependencies.lock.json).

升级已有构建环境时，请重新运行相应平台的依赖脚本，应用 V1.2.00 的 [OCCT 轮廓修复补丁](scripts/patches/occt-7.9.3-hlr-contour.patch)，更新四视图消隐所用的动态库。

When upgrading an existing build environment, rerun the platform bootstrap script. It applies the [OCCT contour patch](scripts/patches/occt-7.9.3-hlr-contour.patch) and updates the libraries used for hidden-line removal in four-view drawings.

### macOS arm64

需要 Apple Silicon Mac、Xcode Command Line Tools 和 Python 3。  
Use an Apple Silicon Mac with Xcode Command Line Tools and Python 3.

```sh
bash scripts/bootstrap-macos.sh --jobs 6
export PATH="$PWD/.tools/venv/bin:$PATH"
cmake -C .deps/paths.cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=12.0 -DSTP_BUILD_TESTS=ON
cmake --build build --parallel 6 --target STPViewer \
  stp_core_tests stp_measurement_tests stp_pmi_tests stp_job_queue_tests \
  stp_placement_tests stp_transform_panel_tests stp_section_color_tests \
  stp_bom_outline_tests stp_color_edit_tests stp_projection_tests \
  stp_drawing_job_tests stp_export_scene_tests stp_html_export_tests stp_drawing_tests
ctest --test-dir build --output-on-failure
bash scripts/package-macos.sh build/STPViewer.app
```

### Windows x64

需要 Visual Studio 2022 C++ Build Tools、Windows SDK 和 Python 3.12 或更高版本。双击 `build-windows.cmd`，或在 PowerShell 运行以下命令。

Install Visual Studio 2022 C++ Build Tools, the Windows SDK and Python 3.12 or later. Double-click `build-windows.cmd` or run the following command in PowerShell.

```powershell
./scripts/build-windows.ps1 -Jobs 4
```

脚本初始化编译器、准备依赖、运行回归测试，并生成 ZIP 和单文件 EXE。界面与打包自检需要图形桌面和 OpenGL。也可在 GitHub Actions 中手动触发双平台便携构建。

The script sets up the compiler and dependencies, runs regression tests and creates a ZIP and a portable EXE. UI and package tests require a graphical desktop and OpenGL. You can also trigger portable builds for both platforms in GitHub Actions.

## 文档与样例 / Documentation and examples

- [V1.2.00 使用说明 / V1.2.00 feature guide](doc/release-v1.2.00.md) · [V1.1.00 更新说明 / V1.1.00 release notes](doc/release-v1.1.00.md)
- [完整使用与构建说明 / User and build guide](STP_README.md) · [Windows 构建说明 / Windows build guide](WINDOWS_BUILD.md)
- [Excel 装配树、着色与全屏 / Excel assembly tree, colors and full screen](doc/bom-color-fullscreen.md)
- [工程测量 / Engineering measurements](doc/stp_mac_measurement.md) · [Windows 测量与便携 EXE / Windows measurements and portable EXE](doc/stp_windows_measurement.md)
- [抓手摆放 / Moving parts with the grab tool](doc/stp_mac_part_grab.md)
- [样例及来源 / Samples and sources](samples/README.md) · [测试与已知边界 / Validation and limitations](VALIDATION.md) · [参与开发 / Contributing](CONTRIBUTING.md)

试用 [measurement-reference.step](samples/measurement-reference.step) 测量半径、直径、圆心和轴线，再用 [measurement-extension.step](samples/measurement-extension.step) 对比有界几何与无限延伸直线或平面的测量结果。测量质量前请提供有效密度。

Use `measurement-reference.step` to explore radii, diameters, centers and axes. With `measurement-extension.step`, compare distances to bounded geometry with distances to infinite lines or planes. Supply a valid density before measuring mass.

## 许可与致谢 / License and credits

源码沿用 [BSD-2-Clause 许可](LICENSE.txt)，保留 Mayo / Fougue SAS 的原始版权声明。Qt、OCCT 及其他组件适用各自的许可。参见[第三方声明](THIRD_PARTY_NOTICES.md)和 [Mayo 原始介绍](README-Mayo.md)。

The source retains the BSD-2-Clause license and the original Mayo / Fougue SAS copyright notice. Qt, OCCT and other components retain their respective licenses. See the [third-party notices](THIRD_PARTY_NOTICES.md) and [original Mayo README](README-Mayo.md).

**Powered by AEME** · [问题与建议 / Feedback](https://github.com/Xiaoyang899/STPViewer/issues) · [xiaoyang8992@gmail.com](mailto:xiaoyang8992@gmail.com)
