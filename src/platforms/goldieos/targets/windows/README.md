# 润和 Windows 模拟器

构建入口已迁移至 src/platforms/goldieos/targets/windows；旧目录的缓存需重新配置。Windows 网络实现位于 components/network/windows，运行时位于 components/runtime/windows。

与 WS63 烧写固件复用应用生命周期、LVGL 对话页面和音频转换/缓冲代码。Windows 使用 ConvAI SDK 26.8.0 静态库、润和 BSP 的虚拟显示和鼠标触摸，以及独立的 WinMM 采集与播放设备。

模拟器直接使用 Windows 的有线或无线网络，更换网络请在 Windows 中操作。网络状态显示系统报告的可用性。网络、时间和云配置就绪后自动发起会话。正常断网收束后，网络恢复时自动连接。系统在线而当前云会话中断时，收束成功后按 1、2、4、8、16、30 秒间隔重试。

## 构建

需要本工程内的 GoldieOS 运行归档、64 位 MinGW GCC/G++、CMake 和 Ninja，不需要同级示例仓库。在 unified-app 根目录运行（工具不在 PATH 时使用其绝对路径）：

```powershell
cmake -S . -B build-hoperun-win -G Ninja -DUNIFIED_TARGET=goldieos_windows -DCMAKE_C_COMPILER=<MinGW根>/bin/gcc.exe -DCMAKE_CXX_COMPILER=<MinGW根>/bin/g++.exe -DCMAKE_BUILD_TYPE=Release
cmake --build build-hoperun-win -j6
```

可传入 CONVAI_SDK_ROOT、WS63_LOCAL_CONFIG 覆盖默认配置；GOLDIEOS_ROOT 由工程内归档解压得到。公共 CMake 校验并解压本地 LVGL 源码包。固件的独立构建入口和命令见 [GoldieOS README](../../README.md)，两个目标使用不同构建目录。

默认 `UNIFIED_DIALOG_MODE=AUTO`，连接就绪后自动拾音。另建目录并传入 `-DUNIFIED_DIALOG_MODE=PUSH_TO_TALK` 可选按住说话。按下 Start 立即采集，也会中断当前播报。松开时停止采集，发送有效尾帧后提交一次，再请求云端生成回答。Start 控制语音输入，两种模式的页面均无主动断开操作。

正式联调可在构建目录运行 `unified_ai_simulator.exe`。系统网络、时间、云配置、麦克风和扬声器需就绪。

两种目标默认读取同一个 config/ws63.local.h，修改鉴权后重新配置并编译。SDK 在 Windows 也校验证书。独立工程不再复制旧 convai.cfg 示例；鉴权以编译时的 ws63.local.h 为准。私有头文件和包含鉴权的 EXE、固件均不入库。

## 验证范围

Windows 使用系统默认录音和播放设备。上行沿用 G711A 麦克风声道和静音参考声道。按住说话需要 WinMM 输入设备报告样本数或整帧字节数，以判定松开时的采样边界。

开发构建可传入 `-DBUILD_TESTING=ON -DWS63_LOCAL_CONFIG=<源码目录>/config/ws63.local.h.example`，通过 `ctest --test-dir <构建目录> --output-on-failure` 运行回归及 WinMM、SDK 替身用例。替身测试覆盖按压边界、设备排空、打断及重连状态。按住说话在关闭服务端 VAD 后通过同一个 WebSocket 按序发送 `input_audio_buffer.commit` 和 `response.create`。日志记录这两个请求的 SDK 返回码。真实云复测需核对 `input_audio_buffer.committed` 后出现新一轮 `response.created` 和可听回答，并独立验证设备采样、停止和会话恢复。

按住说话每个 SDK 引擎最多提交一轮。下一轮使用独立引擎身份隔离旧回调，应用会话身份保持一致。换引擎后的云端历史连续性需实测。

固定 SDK 的公开下行回调没有回答 ID，也没有可靠的音频结束通知。按住说话模式收到回答生成结束提示后会排空当前播放，并在设备排空时显示待机。已准入的当前回合若还有迟到音频，会继续播放并在再次排空后恢复待机。下一次按下、取消或断线会撤销旧回合的下行资格。替身用例验证了这些事件次序，实际可听播报和云侧回合归属需在设备与云会话中核验。