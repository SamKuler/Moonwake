# MediaRemote Adapter 源码

上游：https://github.com/ungive/mediaremote-adapter

固定提交：`0e82bf1c44ec39554fbfc402ec88a48c6ae2a0fd`。源码、构建文件和 Perl 脚本保持上游原样，许可证见 `LICENSE`（BSD-3-Clause）。Moonwake 构建从本目录生成 framework，将其和脚本一同打包，由 `/usr/bin/perl` 子进程加载。应用主程序仅消费 JSON 元数据。
