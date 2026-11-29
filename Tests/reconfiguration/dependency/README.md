# JUCE 重配置依赖合同测试

macOS 上的独立 CMake harness。测试进程只初始化消息循环；所有音频块在内存中处理，VST3 fixture 没有编辑器。

```sh
cmake -S Tests/reconfiguration/dependency -B build-dependency -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-dependency -j 6
ctest --test-dir build-dependency --output-on-failure
```

准备器使用固定本地 JUCE Git 对象和正式两份 patch。`dependency-preparation` 验证导出、缓存复用、准备器/patch/许可 provenance 散列，以及错误 patch 的拒绝。patch 字节变化也隔离 JUCE binary 目录，包含 nested juceaide 配置。

`dependency-scanner` 在独立进程发现原生 VST3 ABI fixture。`dependency-contract` 覆盖 defer 的零操作边界、同栈重入、后台 ingress、两个实例、精确原生返回码、可选 setProcessing、实际布局兼容、同值 latency、无 handler 兼容及永久退休。

`GraphStatusTests.inc` 编译进测试专用 JUCE module translation unit，通过 `JUCE_UNIT_TESTS` friend peer 控制现有 sequence exchange 的竞争。它验证旧有效序列继续处理、required revision 阻止旧节点执行、新序列接管及原 JUCE 退休机制的对象析构。产品没有新增测试开关方法。

80 ms 原生 prepare barrier 与音频线程互相确认阶段：2、6、8、10 声道各完成 64 个内存 callback 后才释放 barrier。断言使用完成数、各声道值与原生阶段；打印的 max/p95/p99 仅为运行观察。测试中的 admission gate 是依赖 API 的独立消费者，产品的 20 ms 包络和设备生命周期由整合测试验证。

`dependency-teardown` 独立验证销毁期 IComponentHandler2::setDirty，不创建窗口。合同测试还覆盖普通 prepare/release/reset/layout 内的同步请求、before/native/listener/after 内的两阶段 retirement、活跃 mono/stereo 加停用 aux 的预检、原生成功但布局不匹配，以及同步 latency listener 的嵌套序列发布。测试记录 native 操作计数和 lease 闭合，避免仅依赖完成通知。
