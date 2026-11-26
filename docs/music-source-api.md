# Moonwake 音乐来源扩展

macOS 版 Moonwake 可以运行用户导入的单个 UTF-8 JavaScript 文件。扩展由作者提供目录、歌词、封面或播放地址。提供方标识和曲目标识共同确定曲目身份。扩展作者负责说明服务权限、使用条件和数据处理方式。使用音乐作品和外部服务所需的授权由相应权利人或服务方确定。

## Moonwake Source API 1

`moonwake.version` 为字符串 `1.0.0`。脚本调用一次 `moonwake.register(manifest, handler)`。注册可以在异步 HTTP 回调中完成。每次检查或调用都会创建新的脚本上下文，handler 接收 `{ provider, action, params }` 并返回 Promise。

```js
moonwake.register({
    name: 'Field recordings',
    providers: [{
        id: 'field-recordings', name: '现场录音',
        actions: ['details']
    }]
}, async ({ params }) => ({
    items: params.ids.filter(id => id === 'take-07').map(id => ({
        id, title: '林间晚风', artists: ['现场录音组'], album: '山谷', durationSeconds: 42
    }))
}))
```

清单可包含 `author`、`version`、`description` 和 HTTP(S) `homepage`。最多声明 64 个提供方。每个提供方包含唯一 `id`、显示名称 `name`、`actions` 和可选 `qualities` 数组。提供方 ID 和音质名允许 ASCII 字母、数字及 `-_.~`，最长 128 个字符。扩展只会收到其声明的操作。

| 操作 | 参数 | 结果 |
| --- | --- | --- |
| `search` | `query, cursor?, limit` | `{ items, nextCursor, total? }` |
| `playlist` | `input, cursor?, limit` | `{ id, name, description?, artworkUrl?, items, nextCursor, total? }` |
| `details` | `ids` | `{ items }` |
| `lyrics` | `id, publicMusicInfo?` | `{ lyric, tlyric?, rlyric?, lxlyric? }` |
| `artwork` | `id, publicMusicInfo?` | `{ url }` |
| `resolve` | `id, quality?, publicMusicInfo?` | `{ url, headers?, version?, mimeType?, sizeBytes? }` |

曲目条目包含 `id`、`title`、`artists` 字符串数组、`album`、非负 `durationSeconds`，可选 `artworkUrl`、`externalUrl` 和对象 `publicMusicInfo`。每页及每次详情查询最多 50 条，下一页游标最多 1024 个字符，末页返回 `nextCursor: null`。歌单 `id` 应支持再次作为 `playlist.input` 刷新。曲目 ID 使用稳定字符串，保留前导零和完整精度。提供方决定 ID 的语义。共享同一提供方的目录与播放扩展须使用一致的曲目标识。自定义服务使用自己的提供方命名空间；改用不兼容的 ID 语义时，须分配新的提供方 ID。

播放地址接受 HTTP(S)。可选请求头由字符串组成，可选 `version` 标识内容版本，`sizeBytes` 为非负整数字节数。宿主根据请求的提供方和曲目标识确定缓存身份。播放地址与请求头仅供本次运行使用。对会过期的分段地址，服务器宜提供强 ETag 与稳定的同源 Content-Location，或由扩展提供随内容变化的非空 `version`。重新解析后，宿主校验强 ETag、实际长度、内容版本以及表示身份，再打开新的解码器。`publicMusicInfo` 用于两份扩展间传递公开歌曲详情，目录作者须选择可公开共享的字段。

## 兼容脚本协议

`lx.env` 为 `desktop`，`lx.version` 为字符串 `2.0.0`。文件开头的 JSDoc 注释承载 `@name` 和可选 `@author`、`@version`、`@description`、`@homepage`。`lx.currentScriptInfo` 提供这些字段及 `rawScript`。通过 `lx.on(lx.EVENT_NAMES.request, handler)` 安装异步处理函数，以 `lx.send(lx.EVENT_NAMES.inited, { sources })` 声明能力。`lx.EVENT_NAMES.updateAlert` 接受一次 `{ log, updateUrl? }`，日志与更新链接各限 1024 个字符。来源详情保留当前脚本版本最新的一条提示，相同提示合并。用户可点击 HTTP(S) 更新链接或清单主页。

`sources` 每个条目的 `type` 为 `music`，`name` 可选，`actions` 和 `qualitys` 为数组。在线提供方的音质可取 `128k`、`320k`、`flac`、`flac24bit`；local 使用空数组。回调收到 `{ source, action, info }`，其中 `info.musicInfo` 保持目录传入的 `publicMusicInfo` 对象以及字段类型。`musicUrl` 另含 `info.type`，在线来源取选定音质，local 取 `null`。`musicUrl` 和 `pic` 返回地址字符串，`lyric` 返回歌词对象。

## HTTP 与数据工具

`moonwake.request` 和 `lx.request` 使用相同签名 `request(url, options, callback)`，返回取消函数。回调签名为 `(error, response, body)`，`response` 提供 `statusCode`、`headers` 和同一 `body`。HTTP 状态码随响应交给扩展处理。传输、解码、超时和取消错误交给回调的第一个参数。

请求可指定 `method`、字符串 `headers` 和毫秒 `timeout`。请求体选用 `body`、URL 编码 `form` 或 multipart `formData`。原始 body 支持字符串、字节和 JSON 对象。multipart 字段支持文本、字节或 `{ value, options: { filename, contentType } }`。响应按 Content-Type 解析，JSON 转为对象或值，文本、XML 和无类型响应按 UTF-8 解码，其他类型返回 Uint8Array。网络连接使用独立的临时会话，执行系统 ATS 并允许本地网络。安全重定向规则由 Moonwake 的 HTTP 传输统一实施。

`moonwake.utils` 与 `lx.utils` 提供以下操作。

| 函数 | Moonwake 支持的输入和返回 |
| --- | --- |
| `buffer.from(value, encodingOrOffset?, length?)` | 字符串支持 utf8、hex、base64 编码。数组和 typed array 按元素复制为 Uint8Array，ArrayBuffer 可指定字节偏移和长度并共享底层内存。 |
| `buffer.bufToString(bytes, encoding?)` | 对当前字节视图转为 utf8、hex 或 base64 字符串。无效 UTF-8、hex 或 base64 会抛出异常。 |
| `crypto.aesEncrypt(bytes, mode, key, iv)` | 支持 aes-128-cbc 和 aes-128-ecb，采用 PKCS#7 填充，返回 Uint8Array。CBC 需要 16 字节 IV。 |
| `crypto.md5(value)` | 返回小写十六进制摘要。字符串以 UTF-8 计算。 |
| `crypto.randomBytes(size)` | 返回指定长度的安全随机 Uint8Array。 |
| `crypto.rsaEncrypt(bytes, publicKey)` | 使用临时导入的 RSA 公钥进行 PKCS#1 v1.5 加密，返回 Uint8Array。可使用 PKCS#1 RSA PUBLIC KEY PEM。 |
| `zlib.inflate(bytes)`、`zlib.deflate(bytes)` | 输入和输出采用 zlib 包装格式，返回 Promise&lt;Uint8Array&gt;。 |

脚本运行于系统 JavaScriptCore。支持 ECMAScript 与 Promise，console 接受常用日志调用并丢弃日志内容。DOM、Node.js、模块加载、系统文件、shell、应用凭据、定时器和 DevTools 均在支持范围以外。

每项工作使用独立进程，同时最多运行 2 个进程，每进程最多 4 个 HTTP 请求。单个脚本上限 2 MiB，JSON 与单次 HTTP 内容上限 8 MiB，解压上限 16 MiB，父进程同时监督常驻内存（RSS）和操作系统计入进程的物理内存占用（含压缩或换出的私有页）。父进程每 5 ms 采样一次，发现任一指标超过 256 MiB 后终止进程；采样与调度间隔内可能短暂超限，单次工作期限为 20 秒。输入脚本按精确字节校验摘要，替换后须重新导入。返回的 JSON 最多嵌套 64 层，每个对象最多 512 个字段，整个结果最多包含 65,536 个节点。容器、属性名和标量各计一个节点。整数范围为有符号 64 位，浮点数须有限。
