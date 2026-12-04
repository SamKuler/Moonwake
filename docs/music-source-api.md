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
| `collections` | `cursor?, limit` | `{ items, nextCursor, total? }`，榜单或歌单目录 |
| `playlist` | `input, cursor?, limit` | `{ id, name, description?, artworkUrl?, items, nextCursor, total? }` |
| `artist` | `id, section, cursor?, limit` | `{ id, name, description?, artworkUrl?, items, nextCursor, total? }`，`section` 为 `"tracks"`（曲目列表）或 `"albums"`（专辑摘要列表） |
| `album` | `id, cursor?, limit` | `{ id, name, artists?, artistRefs?, year?, description?, artworkUrl?, items, nextCursor, total? }` |
| `details` | `ids` | `{ items }` |
| `lyrics` | `id, publicMusicInfo?` | `{ lyric, tlyric?, rlyric?, lxlyric? }` |
| `artwork` | `id, publicMusicInfo?` | 有封面时返回 `{ url }`，缺少封面时返回 `{}` 或 `null` |
| `resolve` | `id, quality?, publicMusicInfo?` | `{ url, headers?, version?, mimeType?, sizeBytes? }` |

### 歌词响应

歌词响应中的 `lyric` 是原文字符串；`tlyric` 是译文，`rlyric` 是读音文本，`lxlyric` 是兼容逐字歌词。三个可选字段接受省略、`null` 或空字符串。原文可为空，此时至少另一路包含可读内容。每路歌词文本最多 1 MiB。来源缓存保留四路原始文本，离线读取也保留译文与读音。

LRC 时间戳支持 0 至 3 位小数，各路 `[offset:毫秒]` 独立应用后按整数毫秒合并；例如 `.2`、`.20` 与 `.200` 指向同一组。对应组按原文、读音、译文呈现，并使用原文的跳转时间。来源本身存在时间错位时，未匹配行按各自时间保留，Moonwake 按提供的时间轴呈现。没有时间轴的整路文本或混合流中的无轴段作为独立段落显示。

兼容逐字格式为 `[分钟:秒.毫秒]<句内开始毫秒,持续毫秒>文字`；Enhanced LRC 可在句内使用 `<分钟:秒.毫秒>`。Moonwake 保留并使用这些字词时间驱动高亮和上浮，完整逐字源文本保留在缓存中。来源应把 QRC、KRC、TTML 或 Lyricsfile YAML 等其他格式转换为上述文本格式。译文与读音由来源提供，Moonwake 直接展示其内容。普通 LRC 的同时间多行缺少角色标记时，会完整保留为原文多行。

外部媒体歌词查询复用 `search` 与 `lyrics` 动作：宿主用歌曲元数据搜索已选目录，校验候选的艺人、版本、专辑和时长，再将匹配结果的 `id` 与原始 `publicMusicInfo` 交给已选歌词来源。目录与歌词可以来自两个扩展。这些查询受扩展网络权限、独立进程、请求取消和缓存规则约束，适用于提供歌曲信息的外部播放器。

### 目录与曲目

`collections` 为可选能力，同一提供方同时声明 `playlist`。每页最多 50 个目录条目，条目包含稳定字符串 `id`（允许 ASCII 字母、数字及 `-_.~`，最长 256）、`name`（最长 1024）和 `kind`（`chart`、`playlist` 或 `newRelease`），可选 `category`（来源提供的公开分类名称，最长 128）、`description`（最长 4096）及 HTTP(S) `artworkUrl`。同页和后续分页中的 ID 保持唯一；`nextCursor` 使用字符串或末页 `null`，游标不可循环，`total` 为可选非负整数。点击目录条目后，将该 `id` 作为 `playlist.input` 读取曲目。未声明此能力时，可使用搜索和歌单链接预览。

`artist` 与 `album` 为可选能力，用于从曲目或专辑摘要进入歌手页和专辑页。参数 `id` 遵循稳定标识规则（允许 ASCII 字母、数字及 `-_.~`，最长 256），响应须返回与请求一致的 `id`、非空 `name`（最长 1024）、可选 `description`（最长 4096）及 HTTP(S) `artworkUrl`，以及每页最多 50 条的 `items`、`nextCursor`（字符串或末页 `null`，最长 1024 且不可循环）和可选非负整数 `total`。`artist` 按 `section` 区分请求内容：`section: "tracks"` 返回曲目列表；`section: "albums"` 返回专辑摘要列表，每项包含稳定且同页及跨分页唯一的 `id`、非空 `name`（最长 1024），可选 `artists`（最多 64 项，每项非空且最长 512）、非负整数 `year`（上限 100000）、非负整数 `trackCount`、`description`（最长 4096）及 HTTP(S) `artworkUrl`。`album` 响应另可包含 `artists`、`artistRefs` 和非负整数 `year`（上限 100000），其 `items` 为曲目列表。

曲目条目包含 `id`、`title`、`artists` 字符串数组、`album`、非负 `durationSeconds`，可选 `artworkUrl`、`externalUrl`、对象 `publicMusicInfo`、`artistRefs`（最多 64 项 `{ id, name }`，`name` 非空且最长 512）、`albumRef`（对象 `{ id, name }`，`name` 非空且最长 1024），以及非负整数 `trackNumber`、`discNumber`、`year`（上限 100000）。每页及每次详情查询最多 50 条，下一页游标最多 1024 个字符，末页返回 `nextCursor: null`。歌单 `id` 允许 ASCII 字母、数字及 `-_.~`，最长 256，应支持再次作为 `playlist.input` 刷新。`details` 响应中的曲目 ID 保持唯一；请求包含相同 ID 时返回一份详情，歌单分页可保留重复曲目。曲目 ID 使用稳定字符串，保留前导零和完整精度。提供方决定 ID 的语义。共享同一提供方的目录与播放扩展须使用一致的曲目标识。自定义服务使用自己的提供方命名空间；改用不兼容的 ID 语义时，须分配新的提供方 ID。

### 播放地址与缓存

播放地址接受 HTTP(S)。公网 HTTP 连接需要为该扩展开启 Allow HTTP；本地网络连接遵循系统规则。可选请求头由字符串组成，可选 `version` 标识内容版本，`sizeBytes` 为非负整数字节数。宿主根据请求的提供方和曲目标识确定缓存身份。播放地址与请求头仅供本次运行使用。对会过期的分段地址，服务器宜提供强 ETag 与稳定的同源 Content-Location，或由扩展提供随内容变化的非空 `version`。重新解析后，宿主校验强 ETag、实际长度、内容版本以及表示身份，再打开新的解码器。`publicMusicInfo` 用于两份扩展间传递公开歌曲详情，目录作者须选择可公开共享的字段。

## 兼容脚本协议

`lx.env` 为 `desktop`，`lx.version` 为字符串 `2.0.0`。文件开头的块注释（`/** … */`、`/*! … */` 或 `/* … */`）承载 `@name` 和可选 `@author`、`@version`、`@description`、`@homepage`。`lx.currentScriptInfo` 提供这些字段及 `rawScript`。通过 `lx.on(lx.EVENT_NAMES.request, handler)` 安装异步处理函数，以 `lx.send(lx.EVENT_NAMES.inited, { sources })` 声明能力。`lx.EVENT_NAMES.updateAlert` 接受一次 `{ log, updateUrl? }`，日志与更新链接各限 1024 个字符。来源详情保留当前脚本版本最新的一条提示，相同提示合并。用户可点击 HTTP(S) 更新链接或清单主页。

`sources` 每个条目的 `type` 为 `music`，`name` 可选，`actions` 和 `qualitys` 为数组。提供方键与音质标识允许 ASCII 字母、数字及 `-_.~`，长度为 1–128 个字符。在线提供方声明最多 32 个互不重复的自有音质标识，Moonwake 按声明呈现并原样传递；local 使用空数组。提供方 ID 原样采用脚本声明的键，回调的 `source` 使用同一个值。目录来源与播放来源通过相同的提供方 ID 配对。回调收到 `{ source, action, info }`，其中 `info.musicInfo` 保持目录传入的 `publicMusicInfo` 对象以及字段类型。`musicUrl` 另含 `info.type`，在线来源取选定音质，local 取 `null`。`musicUrl` 和 `pic` 返回地址字符串，`lyric` 返回歌词对象。

## HTTP 与数据工具

`moonwake.request` 和 `lx.request` 使用相同签名 `request(url, options, callback)`，返回取消函数。回调签名为 `(error, response, body)`，`response` 提供 `statusCode`、`headers` 和同一 `body`。HTTP 状态码随响应交给扩展处理。传输、解码、超时和取消错误交给回调的第一个参数。

请求可指定 `method`、字符串 `headers` 和毫秒 `timeout`。请求体选用 `body`、URL 编码 `form` 或 multipart `formData`。原始 body 支持字符串、字节和 JSON 对象。multipart 字段支持文本、字节或 `{ value, options: { filename, contentType } }`。Moonwake API 的响应按 Content-Type 解析，JSON 转为对象或值，文本、XML 和无类型响应按 UTF-8 解码，其他类型返回 Uint8Array。兼容 API 将正文解码为 UTF-8 字符串，尝试 JSON 解析，无法解析时保留文本，与兼容脚本的返回约定一致。兼容脚本的 `timeout` 指定响应等待时间；未指定时请求覆盖宿主的剩余工作期限，整项工作仍限制为 20 秒。扩展自行处理 HTTP 状态，最终执行失败时附上最近一次失败响应的 HTTP 状态码。

HTTPS 连接使用独立的 NSURLSession 临时会话，执行系统 ATS 与证书校验。扩展请求默认遵循系统 ATS（含本地网络规则）；用户在 Settings → Music Sources → Extensions 的已选扩展“…”菜单中勾选 Allow HTTP 后，该扩展的 HTTP 请求通过 macOS 系统 curl 传输，其返回的 HTTP 音频地址也获准使用。HTTP 流量以明文传输，宜仅对可信扩展开启。开关按扩展保存，默认关闭；宿主在执行任务前确定权限，脚本清单、请求 options 和返回结果中的同名字段均无法授予权限。新包检查使用默认权限，替换与回退保留用户设置。该开关仅影响所选扩展；HTTPS 仍校验证书，WebDAV 使用连接自身的网络策略，内置元数据请求遵循系统 ATS 并允许本地网络。安全重定向规则由 Moonwake 的 HTTP 传输统一实施。HTTP 兼容路径使用系统手动 HTTP/SOCKS 代理及其例外列表；系统自动代理（PAC 或自动发现）会返回明确的不支持提示。HTTPS 保留 NSURLSession 的原生代理支持。

### 数据工具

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

## 运行环境与资源限制

脚本运行于系统 JavaScriptCore，支持 ECMAScript 与 Promise。`console` 提供标准日志、分组、计数和计时方法，日志内容不输出或保存。`setTimeout(callback, delay, ...args)` 返回数字 ID，`clearTimeout(id)` 取消回调；回调在 JavaScript 所属线程的后续轮询中按到期时间执行，使用单调时钟，递归零延迟回调会让出执行机会供 HTTP 完成。定时器沿用每项工作的期限与资源限制，工作结束后释放。DOM、Node.js、模块加载、系统文件、shell、应用凭据、`setInterval` 和 DevTools 均在支持范围以外。

每项工作使用独立进程，同时最多运行 2 个进程，每进程最多 4 个 HTTP 请求。单个脚本上限 2 MiB，JSON 与单次 HTTP 内容上限 8 MiB，解压上限 16 MiB，父进程同时监督常驻内存（RSS）和操作系统计入进程的物理内存占用（含压缩或换出的私有页）。父进程每 5 ms 采样一次，发现任一指标超过 256 MiB 后终止进程；采样与调度间隔内可能短暂超限，单次工作期限为 20 秒。输入脚本按精确字节校验摘要，替换后须重新导入。返回的 JSON 最多嵌套 64 层，每个对象最多 512 个字段，整个结果最多包含 65,536 个节点。容器、属性名和标量各计一个节点。整数范围为有符号 64 位，浮点数须有限。
