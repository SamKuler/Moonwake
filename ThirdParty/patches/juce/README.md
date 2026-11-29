# Moonwake 的 JUCE 构建补丁

上游固定为 JUCE 8.0.12，commit `29396c22c93392d6738e021b83196283d6e4d850`。

`cmake/PreparePatchedJuce.cmake` 从本地 Git 对象导出源码，并依次应用两份补丁：

1. `29396c22-vst3-restart-lifecycle.patch`：VST3 主动重配置的 defer/proceed 生命周期、原生返回码与永久退休。
2. `29396c22-graph-render-status.patch`：实际渲染结果与单调序列 revision，复用上游 sequence exchange。

缓存键包含上游 commit、按顺序排列的补丁 SHA-256 和准备器 SHA-256。导出源码、JUCE 构建目录与 provenance 目录共享该键。provenance 的 `receipt.json` 与补丁、准备器及上游许可组成应用分发所用的依赖来源记录。

原 `ThirdParty/JUCE` checkout 保持原样。此流程需要已有本地 Git 对象；可使用独立目录 `Tests/reconfiguration/dependency` 验证 native VST3 ABI、重配置交错和 graph 节点寿命。

`retireRestartHandler` 立即关闭 restart ingress，并返回借用是否排空。返回 false 时，所有者保留 handler 与实例，在当前 before/native/after 调用栈退出后重试；返回 true 后结束此借用。已 proceed 的尝试始终收到一次 after，包括执行前取消；`RestartResult.cancelled` 标记尝试期间的退休，`completed` 与 `nativeResult` 继续描述已执行的 backend 结果。

普通 prepare、release、reset 和布局事务在退出 backend 锁后调度重入请求。getState 使用独立的寿命登记，保留同步 restart 合同。布局诊断只比较启用总线，并用 `layoutMismatch` 保留第一处 requested/actual arrangement；原生返回码保持原值。
