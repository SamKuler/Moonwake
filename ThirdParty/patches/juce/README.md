# Moonwake 的 JUCE 构建补丁

上游固定为 JUCE 9.0.6，commit `654bdbc7a9db0dae90849b44abe91f339e9f0768`。

`cmake/PreparePatchedJuce.cmake` 从本地 Git 对象导出源码，并依次应用四份补丁：

1. `654bdbc7-vst3-restart-lifecycle.patch`：VST3 主动重配置的 defer/proceed 生命周期、原生返回码与永久退休。
2. `654bdbc7-graph-render-status.patch`：实际渲染结果与单调序列 revision，复用上游 sequence exchange。
3. `654bdbc7-manifest-jobserver.patch`：VST3 manifest helper 的单源文件子构建以串行方式执行，隔离外层 Make jobserver 环境；helper 构建缓存按上游导出路径隔离，使依赖与补丁更新后可复用外层构建目录。
4. `654bdbc7-font-compatibility.patch`：字体数据解析失败时返回空指针，继续使用声明的系统字体回退；保留平台原有可变字体参数，使用 CoreText 的原生 family/style 进行样式匹配。回归覆盖无效数据、实际字重和斜体轮廓。上游修复这些字体行为后可移除。

JUCE 9 已包含扫描 host context 的引用计数修正，因此 VST3 补丁只保留宿主重配置扩展。重配置接口适配新版 headless format，音频图补丁继续使用上游 sequence exchange。

缓存键包含上游 commit、按顺序排列的补丁 SHA-256 和准备器 SHA-256。导出源码、JUCE 构建目录与 provenance 目录共享该键。provenance 的 `receipt.json` 与补丁、准备器及上游许可组成应用分发所用的依赖来源记录。

`ThirdParty/JUCE` checkout 固定到上述上游提交，补丁仅应用于构建目录的导出副本。此流程需要已有本地 Git 对象；可使用独立目录 `Tests/reconfiguration/dependency` 验证 native VST3 ABI、重配置交错和 graph 节点寿命。

`retireRestartHandler` 立即关闭 restart ingress，并返回借用是否排空。返回 false 时，所有者保留 handler 与实例，在当前 before/native/after 调用栈退出后重试；返回 true 后结束此借用。已 proceed 的尝试始终收到一次 after，包括执行前取消；`RestartResult.cancelled` 标记尝试期间的退休，`completed` 与 `nativeResult` 继续描述已执行的 backend 结果。

普通 prepare、release、reset 和布局事务在退出 backend 锁后调度重入请求。getState 使用独立的寿命登记，保留同步 restart 合同。布局诊断只比较启用总线，并用 `layoutMismatch` 保留第一处 requested/actual arrangement；原生返回码保持原值。
