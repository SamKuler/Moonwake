# macOS 直装版更新

Moonwake 的 `OPENSOURCE` 构建默认通过 GitHub Releases 检查新版本。启用 Sparkle 后，手动检查和每周检查都使用指定的 HTTPS 更新源。打开 **Settings → About → Check for updates weekly** 后，用户还可以在 Sparkle 更新窗口选择自动下载与安装。`APPSTORE` 版本由 Mac App Store 管理更新。

## 构建

准备 [Sparkle 2.11.0 官方发行包](https://github.com/sparkle-project/Sparkle/releases/tag/2.11.0) 中的 `Sparkle-for-Swift-Package-Manager.zip`，将本地路径存入 `SPARKLE_ZIP`。`FEED_URL` 指向静态 HTTPS appcast 文件，`PUBLIC_KEY` 为发布方的 Base64 Ed25519 公钥。构建只读取本地归档，按 [官方 Package.swift](https://github.com/sparkle-project/Sparkle/blob/2.11.0/Package.swift) 核验 SHA-256，再校验框架签名。Sparkle 要求 macOS 12 或更高版本。

```sh
cmake -S . -B build-sparkle -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 \
  -DMOONWAKE_DISTRIBUTION_CHANNEL=OPENSOURCE \
  -DMOONWAKE_USE_SPARKLE=ON \
  -DMOONWAKE_SPARKLE_ARCHIVE="$SPARKLE_ZIP" \
  -DMOONWAKE_UPDATE_FEED_URL="$FEED_URL" \
  -DMOONWAKE_UPDATE_PUBLIC_KEY="$PUBLIC_KEY"
cmake --build build-sparkle --target Moonwake --config Release -j 8
app=build-sparkle/Moonwake_artefacts/Release/Moonwake.app
codesign --verify --deep --strict --verbose=2 "$app"
otool -L "$app/Contents/MacOS/Moonwake"
```

主程序应通过 `@rpath/Sparkle.framework/Versions/B/Sparkle` 加载框架。本地构建沿用 Moonwake 的签名身份和 `--timestamp=none`。正式发版时加上 `-DMOONWAKE_RELEASE_BUILD=ON`，按 [Sparkle 嵌套组件签名顺序](https://sparkle-project.org/documentation/sandboxing/#code-signing) 和 [Apple 公证要求](https://developer.apple.com/documentation/security/notarizing-macos-software-before-distribution) 完成 Developer ID 签名、安全时间戳与公证。

## 更新源与验收

1. 每次发版递增 `CFBundleVersion`。用同版 Sparkle 的 [generate_appcast](https://sparkle-project.org/documentation/publishing/) 对最终 DMG、更新说明和 appcast 签名。检查 `channel` 中的 `sparkle:bundleIdentifier` 为 `com.samkuler.moonwake`，先提供 DMG 和说明，再上线 appcast。
2. 在隔离环境中将旧版复制到“应用程序”，手动检查并安装新版。重启后核对版本、签名与播放设置。关闭每周检查，确认手动检查仍可用。
3. 在测试更新源分别替换 appcast 和 DMG 为签名失效的副本，确认客户端拒绝更新。Moonwake 要求[签名更新源和解包前验证](https://sparkle-project.org/documentation/customization/#security-settings)，仅接受应用更新，签名错误始终阻止安装。此策略关闭密钥轮换回退，丢失签名密钥时需通过独立渠道重新分发应用。
