# Moonwake 音乐来源扩展

macOS 直装版 Moonwake 可以运行用户导入的单个 UTF-8 JavaScript 文件。扩展可以提供目录、歌词、封面、播放地址或音频流。提供方标识和曲目标识共同确定曲目身份。扩展作者负责说明服务权限、使用条件和数据处理方式。使用音乐作品和外部服务所需的授权由相应权利人或服务方确定。

## 扩展和播放器各自负责什么

一个扩展可以声明多个提供方。每个提供方用稳定的 `id` 标识一套曲目编号，`name` 用于显示。Moonwake 按提供方和能力配对扩展。相同歌名、显示名称或文件名都无法建立配对。

| 环节 | 扩展负责 | Moonwake 负责 |
| --- | --- | --- |
| 浏览 | 对接服务接口，解析字段，返回稳定 ID、署名、图片地址、分页游标和可选分类 | 绘制目录，按分类筛选，维护历史、选中项和滚动位置 |
| 歌单 | 按原顺序交付条目。按需通过 `details` 批量补齐元数据 | 合并相同查询，校验分页身份和顺序，保留重复曲目，管理队列 |
| 播放 | `resolve` 按曲目和音质返回 URL，或直接提供音频字节 | 按 URL 取回音频或接收脚本流，负责缓存、解码、播放和音频处理 |
| 歌词与封面 | `lyrics` 返回歌词，`artwork` 返回封面地址 | 选择来源，按时间展示歌词，读取、缓存和清理图片 |
| 账号 | 声明支持的操作和访问方式，按协议整理歌单信息 | 显示登录界面，隔离授权状态，管理断开和切换 |
| 请求失败 | 解释平台业务码，区分缺项、访问限制和限流 | 执行请求间隔和暂停，保留已读页面，提供重试入口 |

### 配对和更新

1. 在 **Settings → Music Sources → Extensions** 选择 **Import extension**，核对功能后点击 **Install** 和 **Enable**。
2. 在 **Online Sources** 选择 **Provider**。为同一个提供方分别指定 **Catalogue source**、**Playback source** 和 **Lyrics source**，再从播放源声明的选项中选择 **Audio quality**。
3. 在 **Online** 检查搜索或歌单。提供 `search` 或 `collections` 的来源可直接进入浏览页。`collections` 需要同时声明 `playlist`。只提供 `details` 的目录也可用于补齐已保存曲目的信息。
4. 更新时选中对应的扩展，选择 **Actions → Replace extension…** 并确认新版本。**Roll back extension** 可恢复上一个版本。保持提供方 ID 和曲目 ID 语义稳定，便于继续使用已保存的歌单。

## 从示例开始

在 Settings → Music Sources → Extensions → Developer guide 选择 Save example… 和 Save API guide…，两份文件随当前版本提供。导入 `MoonwakeLyrics.js`，检查声明后点击 Install、Enable。进入 Online，选择 Daybreak，打开 Daily picks 或 By the coast。搜索 Daybreak 可试用带译文的逐字歌词。示例仅使用文件内的虚构曲目，播放地址由具有播放权限的来源通过 `resolve` 提供。

### 一个音乐源如何提供歌单和每日推荐

同一份脚本可同时声明 `collections`、`playlist`、`search` 和 `lyrics` 等能力。宿主负责页面和播放队列，脚本提供相应数据。

1. `collections` 返回歌单入口。例如 `{ id: 'today', name: 'Daily picks', kind: 'playlist', category: 'Discover' }`。
2. 打开该歌单时，`playlist` 收到 `params.input === 'today'`，返回当天的曲目。保持歌单 ID 稳定，刷新时更新内容。示例按本机日期轮换曲目。
3. 保存歌单会将曲目加入本地曲库。用户可主动更新歌单。播放时，宿主再向选定的播放源请求对应曲目的地址。

公开目录直接使用上述脚本操作。提供方还可声明[账号歌单](#账号歌单)，由 Moonwake 在用户授权后向服务读取个人目录。平台的每日推荐由服务提供，Moonwake 的 Daily Mix 在本机生成。

## Moonwake Source API 1

`moonwake.version` 为字符串 `1.6.0`。脚本调用一次 `moonwake.register(manifest, handler)`。注册可以在异步 HTTP 回调中完成。每次检查或调用都会创建新的脚本上下文，handler 接收 `{ provider, action, params }` 并返回 Promise。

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

清单可包含 `author`、`version`、`description` 和 HTTP(S) `homepage`。最多声明 64 个提供方。每个提供方包含唯一 `id`、显示名称 `name` 和 `actions`，可选 `qualities` 数组与 `account` 对象。提供方 ID 和音质名允许 ASCII 字母、数字及 `-_.~`，最长 128 个字符。扩展只会收到其声明的操作。

| 操作 | 参数 | 结果 |
| --- | --- | --- |
| `search` | `query, type?, cursor?, limit` | `{ items, nextCursor, total?, searchScope?, artistResults?, albumResults? }` |
| `collections` | `cursor?, limit` | `{ items, nextCursor, total? }`，榜单或歌单目录 |
| `playlist` | `input, cursor?, limit` | `{ id, name, description?, artworkUrl?, items, nextCursor, total?, orderedTrackIds? }` |
| `artist` | `id, section, cursor?, limit` | `{ id, name, description?, artworkUrl?, items, nextCursor, total? }`，`section` 为 `"tracks"`（曲目列表）或 `"albums"`（专辑摘要列表） |
| `album` | `id, cursor?, limit` | `{ id, name, artists?, artistRefs?, year?, description?, artworkUrl?, items, nextCursor, total? }` |
| `details` | `ids` | `{ items }` |
| `lyrics` | `id, publicMusicInfo?` | `{ lyric, tlyric?, rlyric?, lxlyric? }` |
| `artwork` | `id, publicMusicInfo?` | 有封面时返回 `{ url }`，缺少封面时返回 `{}` 或 `null` |
| `resolve` | `id, quality?, publicMusicInfo?` | [播放地址或资源对象](#播放地址与缓存)，也可返回[音频流](#脚本音频流)（1.6 起） |

Online 默认发送 `type: "all"`。输入 `type:songs`、`type:artists` 或 `type:albums` 可限定范围，宿主将类型和去掉限定词的 `query` 分开传递。省略 `type` 时，扩展按歌曲查询处理。

综合搜索首页可同时返回 `items`、`artistResults` 和 `albumResults`。后两组各最多 `limit` 项，每项包含稳定字符串 `id` 和 `name`，可选 HTTPS `artworkUrl`。专辑可附带 `artists` 和 `year`。空数组表示该类查询无匹配，省略字段时宿主从已加载曲目整理相应分组。单独查询艺人或专辑时，返回相应数组并设置 `items: []` 和 `nextCursor: null`。综合搜索的 `total` 和 `nextCursor` 对应歌曲列表。

多人合作时，将每位署名按顺序写入 `artists`，组合名作为独立的一项。将已知的艺人标识和对应署名写入 `artistRefs`，例如 `"artists": ["A & B", "C"], "artistRefs": [{"id":"c7","name":"C"}]`。宿主按署名关联，保留同名艺人的不同 ID。专辑与曲目的署名分别取自各自的元数据。

常规搜索省略 `searchScope`。当来源只能返回部分范围的结果时，可用 `suggestions` 标记搜索建议，或用 `artist`、`album` 标记准确匹配的歌手、专辑下的曲目。此时 `total` 和 `nextCursor` 仅描述当前范围。后续页应沿用相同的数据来源和顺序。搜索时保留曲目 ID、歌手和专辑引用，便于继续浏览详情。

### 账号歌单

在 `providers` 数组中为同时声明 `collections` 和 `playlist` 的提供方添加 `account`。用户在 Online 选择该来源，打开 **My playlists → Sign in**，用手机扫码确认。授权后 Moonwake 自动读取个人目录。在个人目录的更多菜单中选择 **Disconnect account** 可清除本地登录信息。

脚本的常规 handler 继续处理公开目录。个人目录支持三种接入方式。

- **网站账号**，使用 `account.website`。1.2 支持手动添加网页歌单。1.3 新增独立登录环境、个人目录、喜欢与每日推荐。1.4 新增站内登录面板和个人歌单翻页。
- **平台已有扫码和歌单 API**，使用 1.1 新增的 `account.adapter`，由本地扩展适配平台接口。适用于同一 HTTPS 来源的扫码授权和 Bearer 只读歌单服务。
- **服务使用默认设备授权和歌单接口**，省略 `adapter`，沿用 1.0 行为。下例使用示例域名。

```json
{
  "id": "field-recordings",
  "name": "现场录音",
  "actions": ["collections", "playlist"],
  "account": {
    "serviceUrl": "https://example.com/v1",
    "clientId": "moonwake",
    "scope": "playlists.read"
  }
}
```

`account` 接受以下公开字段，适用于 Moonwake Source API 1。兼容脚本协议只提供原有操作。

| 字段 | 要求 |
| --- | --- |
| `serviceUrl` | 必填。绝对 HTTPS 地址，最长 2048 字符，可带端口和路径。地址中省略用户信息、查询和片段。路径段仅含 ASCII 字母、数字和 `-_.~`，排除空段、`.`、`..` 和百分号编码。宿主去除末尾的单个斜杠。 |
| `clientId` | 默认接口必填，使用适配器时可选，网页模式省略。服务方为公开客户端分配的标识，1–256 个 ASCII 字母、数字或 `-_.~`。 |
| `scope` | 可选。最长 512 字符。用单个空格分隔各权限名，每项仅含 ASCII 字母、数字和 `-_.~:/`。使用适配器时应与申请的权限一致。 |
| `adapter` | 可选。包含 `authorization` 对象及 `request`、`map` 两个函数。 |
| `website` | 网页导入模式。与 `serviceUrl` 配合使用，声明起始页面、歌单链接前缀和目录 ID 前缀。 |
| `capabilities` | 可选。列出账号支持的操作，至少包含 `login`、`playlists`、`logout`，每项只声明一次。 |

#### 账号能力

使用 `moonwake.accountActions` 检查当前宿主支持的操作。这个只读数组供扩展在注册前查询。要在旧版宿主上提供基础歌单，可省略 `capabilities`，并让适配器继续处理 `collections`。完整示例见 [Harbour Feeds](examples/MoonwakeAccountFeeds.js)。

| 操作 | 宿主行为 | 适配器返回值 |
| --- | --- | --- |
| `login` | 用户发起设备授权，宿主显示二维码并处理确认 | 由 `authorization` 声明 |
| `account` | 首次读取个人目录或刷新时显示昵称，翻页沿用 | `{ id, name }`，两个字段均为 1–256 字符的字符串 |
| `playlists` | 读取个人歌单目录 | 与公开 `collections` 同格式 |
| `liked` | 打开喜欢的歌曲 | 曲目页 |
| `daily` | 打开每日推荐 | 曲目页 |
| `recommendations` | 打开该账号的个性化推荐 | 曲目页 |
| `logout` | 宿主移除本机授权，保留已保存到曲库的副本 | 由宿主处理 |

曲目页包含 `items`、`nextCursor` 和可选的 `total`。宿主为喜欢、每日推荐和个性化推荐提供稳定的 ID 与名称，打开对应项目时才读取曲目。个人目录的 `total` 只统计服务返回的歌单。声明能力后请为宿主保留个人歌单 ID 前缀 `mw.account.`。普通歌单详情仍使用 `playlist` 和原始歌单 ID。

默认设备接口支持三项基础操作。适配器可声明全部七项。网站模式可按页面提供的内容添加 `liked` 和 `daily`。公开热门歌单通过 `collections` 提供，独立于账号和本机生成的 Daily Mix。

#### 网站账号

```js
account: {
    serviceUrl: 'https://music.example',
    website: {
        page: '/login',
        libraryPage: '/me/created',
        savedPage: '/me/saved',
        likedPage: '/me/liked',
        dailyPage: '/me/daily',
        loginClass: 'user-avatar',
        routes: ['/playlists/', '/list?id='],
        trackRoutes: ['/song/'],
        idPrefix: 'set-'
    }
}
```

网站账号使用 HTTPS 站点根地址。提供方声明 `collections` 和 `playlist`，读取个人曲目时也需声明 `details`。表中的路径均以单个斜杠开头、最长 256 字符，支持 `/#/` 路由。CSS 类名均为单个名称，省略前导点，最多 64 个 ASCII 字母、数字、下划线或连字符。

| 字段 | 用途 |
| --- | --- |
| `page` | 首次登录入口，由平台显示二维码或其他登录选项。 |
| `libraryPage` | 固定的个人歌单页。也可通过 `libraryLinkClass` 发现个人入口。两者都省略时采用手动浏览。 |
| `loginClass` | 登录成功后才可见的头像或头像容器类名，供宿主识别进入个人页的时机。 |
| `savedPage` | 可选的收藏歌单页。 |
| `likedPage`、`dailyPage` | 可选的喜欢、每日推荐曲目页。宿主将页面实际展示的歌曲按顺序保存为本地列表。 |
| `routes` | 最多 8 个歌单链接前缀，以斜杠、等号或下划线结尾。若提供 `listClass`，可传空数组。 |
| `idFormat` | 缺省时读取最多 32 位数字。填 `alphanumeric` 时允许最多 128 个 ASCII 字母、数字、下划线或连字符。 |
| `idPrefix` | 可选，在网站歌单编号前附加最多 64 个标识符字符。示例的 `/playlists/42` 与 `/#/list?id=42` 均对应 `set-42`。 |
| `listClass` | 可选，个人目录中包含歌单列表项的分组或行类名。可见的 `li` 或 `role="listitem"` 可通过 `data-collection-id`、`data-playlist-id` 或 `data-id` 标注歌单编号，使用 `itemprop="name"` 或标题元素标注名称。 |
| `trackRoutes` | 最多 8 个同站曲目链接前缀，提取的 ID 应能直接传给 `details`，区分大小写。 |

#### 站内登录面板和歌单分页（1.4）

以下字段均为可选的单个 HTML 类名，使用英文字母、数字、下划线和连字符，最多 64 个字符。扩展应先按 `moonwake.version` 判断宿主是否支持 1.4。旧版宿主继续使用原有的 `website` 字段。

| 字段 | 用途 |
| --- | --- |
| `loginPanelClass` | 官方登录面板。宿主展示完整控件，包括站点提供的扫码方式、协议和授权选项。 |
| `loginButtonClass` | 登录入口或其容器。宿主只在显示登录面板时打开有明确登录文字的可见入口。 |
| `scanButtonClass` | 官方登录面板中的扫码方式切换入口，适用于默认显示其他登录方式的站点。 |
| `libraryLinkClass` | 账号导航容器。适用于个人页地址随账号变化的站点。宿主从带有个人歌单或个人主页文字的同站链接中读取路径。 |
| `paginationClass` | 当前个人目录或曲目页的翻页控件容器。宿主跟随可用的下一页按钮，保留分页顺序。 |

**Sign in** 使用服务网站的原始 WebKit 视图。用户自行选择登录方式、阅读协议并确认授权。其他登录窗口只显示服务方页面。扩展仅声明类名和路径，宿主执行固定的界面操作。**Open website** 可随时展开原页面。

登录后，Moonwake 等待个人页内容稳定，再读取歌单名称、编号和可见封面。普通歌单通过 `playlist` 按需翻页，喜欢与日推的曲目快照通过 `details` 每批查询最多 50 首。每组最多自动读取 200 页，每个目录最多保存 1000 份歌单，每份曲目快照上限为 10000 首。重复页、无法识别的个人入口或未完成的分页会提示用户核对。**Browse website** 可以逐页补充网站实际展示的内容。

宿主按账号在后台缓存可用的封面缩略图，网页图片地址仅在当前会话使用。

WebKit 为不同来源和账号隔离站点数据。宿主管理登录环境标识，扩展只接收常规目录参数。替换扩展、切换账号或退出登录时，旧账号的本地访问会被移除。网页中的授权有效期由平台决定。

#### 本地扫码适配器

[Harbour 完整示例](examples/MoonwakeAccount.js) 也附在应用导出的指南末尾。示例的公开歌单可以离线浏览，`music.example` 为演示域名。接入实际服务时，请使用平台授权的接口和客户端标识。

1. 在 `authorization.start` 声明请求二维码的接口，在 `poll` 声明查询授权结果的接口。支持刷新时加上 `refresh`。每项使用 POST，`path` 以单个斜杠开头，追加到 `serviceUrl`。用 `form` 提交字符串字段，或用 `json` 提交 JSON 对象。请求所需的公开客户端标识和权限由扩展写入相应字段。轮询和刷新还需指定 `secretField`，由宿主将设备码或刷新令牌填入请求体的这个顶层字段。
2. 在每项的 `fields` 中把下表中的标准响应字段映射到平台 JSON 路径，例如 `{ device_code: 'link.ticket', verification_uri_complete: 'link.scan', expires_in: 'link.seconds' }`。缺省时读取同名顶层字段。纯扫码可省略 `user_code` 和 `verification_uri`，提供完整的 `verification_uri_complete`。服务返回的二维码地址应与服务同源。适配器仅支持 Bearer，省略 `token_type` 时按 Bearer 处理。
3. 平台以自有状态值表示进度时，用 `fields.status` 指定状态字段，用 `states` 映射到 `authorization_pending`、`scanned`、`approved`、`slow_down`、`expired_token` 或 `access_denied`。已扫码时界面提示用户在手机确认。只有成功返回访问令牌才会保存连接。每次登录最多等待 15 分钟。
4. `request({ action, input, cursor, limit })` 返回 GET 路径及查询串。声明能力时，宿主按上表请求数据，省略能力列表时使用 `collections` 读取目录。详情请求 `playlist` 携带歌单 ID `input`，后续页携带 `cursor`，每页最多 50 项。请用 `encodeURIComponent` 编码查询参数。路径最长 4096 字符，排除域名、片段、点路径段和路径中的百分号编码。
5. `map({ action, input, cursor, limit, data })` 将 JSON 对象或数组转换为昵称信息、目录、歌单详情或曲目页。用稳定的 ID 表示自建和收藏歌单，保留曲目顺序。两个函数均可返回 Promise。

适配器在独立的离线上下文运行，注册阶段也需要能离线完成。Moonwake 负责 HTTPS、轮询、授权响应解析、令牌存储和刷新。扩展只处理目录与歌单数据，请只返回展示和播放所需的元数据。授权接口和歌单请求均拒绝重定向，授权响应和授权配置各限 64 KiB。

#### 默认扫码授权接口

Moonwake 使用 [OAuth 2.0 设备授权流程（RFC 8628）](https://www.rfc-editor.org/rfc/rfc8628.html#section-3)。各接口路径追加在 `serviceUrl` 之后，上例的设备授权地址为 `https://example.com/v1/device/code`。POST 使用 `application/x-www-form-urlencoded`，服务返回 JSON，单次授权响应上限 64 KiB。账号请求全程使用 HTTPS，拒绝重定向，独立于扩展的 **Allow HTTP** 设置。

| 请求 | 表单字段 | 成功响应 |
| --- | --- | --- |
| `POST /device/code` | `client_id`、可选 `scope` | HTTP 200，包含 `device_code`、`user_code`、`verification_uri`、`expires_in`，可选 `verification_uri_complete`、`interval`。 |
| `POST /token` | `client_id`、`device_code`、`grant_type=urn:ietf:params:oauth:grant-type:device_code` | HTTP 200，包含 `access_token` 和 `token_type`（`Bearer`），可选 `expires_in`、`refresh_token`。 |
| `POST /token` 刷新 | `client_id`、`refresh_token`、`grant_type=refresh_token` | 同上。访问令牌过期或歌单接口返回 HTTP 401 时，宿主凭刷新令牌最多刷新一次。 |

两个验证网址各限 2048 字符，协议、主机和端口须与 `serviceUrl` 一致。`device_code` 仅供宿主轮询使用，须与用户码分开，两个验证网址均须排除设备码。

- **Open page** 打开 `verification_uri`，该地址须省略查询串。用户在验证页输入 `user_code`（最多 64 字符）。
- 二维码优先编码 `verification_uri_complete`，该地址可带用户码参数。省略该字段时，二维码使用 `verification_uri`。

设备码有效期 `expires_in` 与轮询间隔 `interval` 均为正整数秒。宿主最多等待 900 秒，默认间隔 5 秒。等待确认时令牌端点返回 HTTP 400 和 `{"error":"authorization_pending"}`。收到 `slow_down` 后，宿主将后续轮询间隔增加 5 秒。拒绝授权、设备码过期、用户取消或其他错误都会结束本次登录。

#### 默认个人目录接口

Moonwake 只在下列 GET 请求中使用 `Authorization: Bearer …`。首次请求省略 `cursor`，后续请求携带上一页的 `nextCursor`。字段和分页约定见[目录与曲目](#目录与曲目)。

| 请求 | 返回内容 |
| --- | --- |
| `GET /playlists?limit=50` | 与 `collections` 相同。用 `category` 区分自建、收藏或每日推荐等分类。 |
| `GET /playlists/{id}?limit=50` | 与 `playlist` 相同。响应中的 `id` 必须与请求一致。服务为每份歌单分配稳定的 ID，排除 `.` 和 `..`。 |

例如，目录中一条每日推荐可以这样返回。

```json
{
  "items": [
    { "id": "daily", "name": "今日选曲", "kind": "playlist", "category": "每日推荐" }
  ],
  "nextCursor": null
}
```

对应的 `GET /playlists/daily?limit=50` 返回当天的曲目。

```json
{
  "id": "daily",
  "name": "今日选曲",
  "items": [
    { "id": "take-07", "title": "林间晚风", "artists": ["现场录音组"], "album": "山谷", "durationSeconds": 42 }
  ],
  "nextCursor": null
}
```

宿主在系统钥匙串保存访问令牌和刷新令牌，按扩展 ID、脚本摘要、提供方 ID 和 `account` 配置隔离。令牌只由宿主使用。请将账号凭据排除在清单、脚本、歌单响应、ID、游标和链接之外。`publicMusicInfo` 只适合公开元数据，播放与歌词扩展也可能收到这些字段。账号授权只用于读取歌单，播放仍由所选播放来源的 `resolve` 提供。

保存到曲库的账号歌单与本次连接绑定。自动刷新令牌会保留绑定，重新扫码授权会建立新连接。用户可以保留旧副本，再从新连接中导入歌单。

### 歌词响应

歌词响应中的 `lyric` 是原文字符串；`tlyric` 是译文，`rlyric` 是读音文本，`lxlyric` 是兼容逐字歌词。三个可选字段接受省略、`null` 或空字符串。原文可为空，此时至少另一路包含可读内容。目录接口每路歌词文本最多 524,288 个字符。来源缓存保留四路原始文本，离线读取也保留译文与读音。

LRC 时间戳支持 0 至 3 位小数，各路 `[offset:毫秒]` 独立应用后按整数毫秒合并；例如 `.2`、`.20` 与 `.200` 指向同一组。对应组按原文、读音、译文呈现，并使用原文的跳转时间。来源本身存在时间错位时，未匹配行按各自时间保留，Moonwake 按提供的时间轴呈现。没有时间轴的整路文本或混合流中的无轴段作为独立段落显示。

兼容逐字格式为 `[分钟:秒.毫秒]<句内开始毫秒,持续毫秒>文字`；Enhanced LRC 可在句内使用 `<分钟:秒.毫秒>`。Moonwake 保留并使用这些字词时间驱动高亮和上浮，完整逐字源文本保留在缓存中。来源应把 QRC、KRC、TTML 或 Lyricsfile YAML 等其他格式转换为上述文本格式。译文与读音由来源提供，Moonwake 直接展示其内容。普通 LRC 的同时间多行缺少角色标记时，会完整保留为原文多行。

外部媒体歌词查询复用 `search` 与 `lyrics` 动作：宿主用歌曲元数据搜索已选目录，校验候选的艺人、版本、专辑和时长，再将匹配结果的 `id` 与原始 `publicMusicInfo` 交给已选歌词来源。目录与歌词可以来自两个扩展。这些查询受扩展网络权限、独立进程、请求取消和缓存规则约束，适用于提供歌曲信息的外部播放器。

### 目录与曲目

`collections` 为可选能力，同一提供方同时声明 `playlist`。每页最多 50 个目录条目，条目包含稳定字符串 `id`（允许 ASCII 字母、数字及 `-_.~`，最长 256）、`name`（最长 1024）和 `kind`（`chart`、`playlist` 或 `newRelease`），可选 `category`（来源提供的公开分类名称，最长 128）、`description`（最长 4096）及 HTTP(S) `artworkUrl`。同页和后续分页中的 ID 保持唯一；`nextCursor` 使用字符串或末页 `null`，游标不可循环，`total` 为可选非负整数。点击目录条目后，将该 `id` 作为 `playlist.input` 读取曲目。未声明此能力时，可使用搜索和歌单链接预览。

`artist` 与 `album` 为可选能力，用于从曲目或专辑摘要进入歌手页和专辑页。参数 `id` 遵循稳定标识规则（允许 ASCII 字母、数字及 `-_.~`，最长 256），响应须返回与请求一致的 `id`、非空 `name`（最长 1024）、可选 `description`（最长 4096）及 HTTP(S) `artworkUrl`，以及每页最多 50 条的 `items`、`nextCursor`（字符串或末页 `null`，最长 1024 且不可循环）和可选非负整数 `total`。`artist` 按 `section` 区分请求内容：`section: "tracks"` 返回曲目列表；`section: "albums"` 返回专辑摘要列表，每项包含稳定且同页及跨分页唯一的 `id`、非空 `name`（最长 1024），可选 `artists`（最多 64 项，每项非空且最长 512）、非负整数 `year`（上限 100000）、非负整数 `trackCount`、`description`（最长 4096）及 HTTP(S) `artworkUrl`。`album` 响应另可包含 `artists`、`artistRefs` 和非负整数 `year`（上限 100000），其 `items` 为曲目列表。

曲目条目包含 `id`、`title`、`artists` 字符串数组、`album`、非负 `durationSeconds`，可选 `artworkUrl`、`externalUrl`、对象 `publicMusicInfo`、`artistRefs`（最多 64 项 `{ id, name }`，`name` 非空且最长 512）、`albumRef`（对象 `{ id, name }`，`name` 非空且最长 1024），以及非负整数 `trackNumber`、`discNumber`、`year`（上限 100000）。每页及每次详情查询最多 50 条，下一页游标最多 1024 个字符，末页返回 `nextCursor: null`。歌单 `id` 允许 ASCII 字母、数字及 `-_.~`，最长 256，应支持再次作为 `playlist.input` 刷新。`details` 响应中的曲目 ID 保持唯一；请求包含相同 ID 时返回一份详情，歌单分页可保留重复曲目。曲目 ID 使用稳定字符串，保留前导零和完整精度。提供方决定 ID 的语义。共享同一提供方的目录与播放扩展须使用一致的曲目标识。自定义服务使用自己的提供方命名空间；改用不兼容的 ID 语义时，须分配新的提供方 ID。

同时支持 `playlist` 和 `details` 的扩展可在歌单第一页返回 `orderedTrackIds`。它是完整歌单的曲目 ID 字符串数组，保留原顺序、重复项和前导零，最多 10,000 项。第一页的 `items` 必须匹配数组开头，提供 `total` 时其值必须与数组长度一致。Moonwake 在当前浏览会话中保存这份顺序，后续通过 `details` 分批补齐曲目信息，每批最多 50 首。旧版宿主仍按 `nextCursor` 请求后续页，扩展应保留原有分页实现。刷新歌单时会重新读取曲目顺序。

### 点击播放时的调用顺序

**Play all** 沿用当前的随机播放设置，**Shuffle** 开启随机播放。随机起播按完整列表中的位置等概率抽取，重复曲目的每次出现都单独参与。提供完整 ID 顺序时，若抽中的位置还未加载，宿主先调用一次 `details` 获取该曲目，起播后再按原顺序分批补齐队列。后续批次到达该位置时沿用已有的播放条目。只提供分页游标时，宿主先收齐分页再抽取首曲。

顺序播放从首批曲目的第一首开始，双击歌曲从选中位置开始。起播后逐页追加曲目，随机模式下新增条目进入本轮剩余队列。后续分页失败时保留已加载的队列，可在目录中重试。

`publicMusicInfo` 是可选的公开元数据对象。播放源应将 `params.id` 作为曲目身份。重新打开已保存的歌单时，内存中的对象可能已释放。目录若声明了 `details`，宿主会尝试补齐信息。原生 `resolve` 在详情不可用时仍会收到 ID，扩展可以独立解析，或报告所缺的字段。LX 的 `musicInfo` 是必填对象，目录需要提供 `details` 和有效的 `publicMusicInfo`。宿主保留原始字段类型。

### 目录请求与限流

Moonwake 在同一次运行中复用公开目录的查询结果，包括搜索、目录列表、歌单、艺人、专辑和曲目详情。相同来源、提供方、操作和参数的并发读取会共用一次调用。每个提供方按顺序处理新请求，两次调用的启动时间至少相隔 250 毫秒。扩展内部的 HTTP 请求仍由扩展组织，适合使用平台提供的批量接口。

通过校验的结果最多保留两分钟，最多 128 条，按响应和参数大小合计 8 MiB。刷新目录或更新已保存的歌单会重新读取来源。账号授权、播放地址、歌词和封面文件各自使用独立的处理流程。

服务返回 HTTP 429 或 HTTP 503 并提供 `Retry-After` 时，宿主按指定时间暂停该来源与提供方的新目录请求。即使扩展仍可交付部分结果，暂停也会生效。HTTP 429 缺少有效等待时间时默认等待 30 秒。扩展也可以在 Promise 拒绝时通过错误对象传递平台明确返回的限流信号。

- `rateLimited: true` 使用默认等待时间。
- `retryAfterSeconds` 指定等待秒数，向上取整，最长 24 小时。
- 平台业务码由扩展解释。请仅在明确限流时设置这些属性。普通访问拒绝、元数据缺失和登录过期应分别说明原因。

可选请求遇到明确的业务限流时，调用 `moonwake.reportRateLimit?.(seconds)` 可保留已有的主结果。省略秒数时默认暂停 30 秒。旧版宿主可用可选调用兼容。暂停期间同一目录操作中的后续 HTTP 调用会收到错误回调，已发出的请求自行结束。仅在提供方明确要求降低频率时使用。HTTP 状态码和响应体中的业务码各自解释。

```js
// ranks 已取得，推荐歌单属于可选内容。
try {
    return { items: [...ranks, ...await recommendations()], nextCursor: null }
} catch (error) {
    if (error.rateLimited) moonwake.reportRateLimit?.(error.retryAfterSeconds)
    return { items: ranks, nextCursor: null }
}
```

暂停期间已缓存的页面仍可使用。分页失败时宿主保留已有条目和下一页游标，用户可以在稍后重试。

### 播放地址与缓存

Source API 1.5 统一了原生 `resolve` 和兼容脚本 `musicUrl` 的返回格式。只需一个 HTTP(S) 地址时，可以直接返回字符串。需要指定请求头、内容版本、媒体类型或文件大小时，返回资源对象。兼容旧版宿主时，原生扩展使用对象，LX 扩展使用字符串。

```js
return {
    url: 'https://media.example/recordings/001',
    headers: { Accept: 'audio/flac' },
    version: 'take-2',
    mimeType: 'audio/flac',
    sizeBytes: 2457600
}
```

播放地址接受 HTTP(S)。公网 HTTP 连接需要为该扩展开启 Allow HTTP；本地网络连接遵循系统规则。可选请求头由字符串组成，可选 `version` 标识内容版本，`sizeBytes` 为非负整数字节数。宿主根据请求的提供方和曲目标识确定缓存身份。播放地址与请求头仅供本次运行使用。对会过期的分段地址，服务器宜提供强 ETag 与稳定的同源 Content-Location，或由扩展提供随内容变化的非空 `version`。重新解析后，宿主校验强 ETag、实际长度、内容版本以及表示身份，再打开新的解码器。`publicMusicInfo` 用于两份扩展间传递公开歌曲详情，目录作者须选择可公开共享的字段。

宿主优先使用已启用且符合条件的首选播放源。首选源不可用或未指定时，从列表中第一个可用的播放源开始。解析、传输、媒体校验或解码失败后，宿主按扩展列表顺序尝试同一提供方下其他已启用且支持 `resolve` 的播放源。每个候选扩展独立解析同一曲目，使用自己的请求头、HTTP 权限和缓存。已选音质可用时优先沿用，否则使用该扩展的默认档。LX 扩展需要目录提供 `details`。

预加载、普通播放和系统播放可以复用成功的解析结果。同一音源内的地址续期仍校验版本和长度。换源时，宿主为新资源重新建立解码器或系统播放会话，并按时间接续。对象音频仍须满足当前节目和声场要求。取消请求会终止尝试。所有音源均失败时，通知逐项列出扩展名称和错误原因。

### 脚本音频流

从 Source API 1.6 起，原生 `resolve` 和 LX 兼容脚本的 `musicUrl` 可以直接交付一首曲目的音频。扩展负责获取数据并按顺序交付，Moonwake 从字节流读取、缓存并解码。音频格式与播放文件时相同，例如 WAV、FLAC、MP3 或 M4A。每个分块都是同一份文件中连续的一段。

| 返回值 | 行为 |
| --- | --- |
| `Uint8Array` 或 `ArrayBuffer` | 直接提供完整音频，宿主按视图的实际长度读取 |
| 可异步迭代的对象，例如 `async function*` 返回的生成器 | 每次交付一个 `Uint8Array` 或 `ArrayBuffer`，结束时确定长度 |
| `{ stream, sizeBytes?, mimeType?, version? }` | `stream` 接受上述字节或分块迭代器。已知总长度时建议传入 `sizeBytes`，系统播放建议提供 `mimeType` |

例如，以下函数将支持 Range 的固定版本音频按 512 KiB 分段交付。扩展在播放处理函数中调用 `return audioResource(url, sizeBytes, 'audio/flac')`。示例显式请求二进制响应，适用于省略 Content-Type 的服务。

```js
function audioResource(url, sizeBytes, mimeType) {
    async function* chunks() {
        const step = 512 * 1024
        for (let start = 0; start < sizeBytes; start += step) {
            const end = Math.min(sizeBytes, start + step) - 1
            const headers = { Range: 'bytes=' + start + '-' + end }
            const response = await new Promise((resolve, reject) =>
                moonwake.request(url, { headers, responseType: 'arraybuffer' }, (error, result) =>
                    error ? reject(error) : resolve(result)))
            if (response.statusCode !== 206 || response.body.byteLength !== end - start + 1)
                throw Error('Incomplete audio segment')
            yield response.body
        }
    }
    return { stream: chunks(), sizeBytes, mimeType }
}
```

每次解析选择一种返回方式。`url` 和 `headers` 仅用于地址模式。`sizeBytes` 为正整数，必须与全部音频字节数相符。已知长度的长音频累计收到 256 KiB 后即可交给解码器，实际起播时间还取决于容器索引的位置。向后拖动可以复用缓存，跳到未接收的位置会等待相应字节到达。省略长度的分块流会先缓存至结束，适用于长度未知的有限音频。

预加载和播放共用同一次传输。最后一个读取者释放未完成的流时，宿主终止脚本并回收临时缓存。空流、长度不符、脚本异常和传输中断均适用[播放源切换规则](#播放地址与缓存)。

## 兼容脚本协议

`lx.env` 为 `desktop`，`lx.version` 为字符串 `2.0.0`。文件开头的块注释（`/** … */`、`/*! … */` 或 `/* … */`）承载 `@name` 和可选 `@author`、`@version`、`@description`、`@homepage`。`lx.currentScriptInfo` 提供这些字段及 `rawScript`。通过 `lx.on(lx.EVENT_NAMES.request, handler)` 安装异步处理函数，以 `lx.send(lx.EVENT_NAMES.inited, { sources })` 声明能力。`lx.EVENT_NAMES.updateAlert` 接受一次 `{ log, updateUrl? }`，日志与更新链接各限 1024 个字符。来源详情保留当前脚本版本最新的一条提示，相同提示合并。用户可点击 HTTP(S) 更新链接或清单主页。

`sources` 每个条目的 `type` 为 `music`，`name` 可选，`actions` 和 `qualitys` 为数组。提供方键与音质标识允许 ASCII 字母、数字及 `-_.~`，长度为 1–128 个字符。在线提供方声明最多 32 个互不重复的自有音质标识，Moonwake 按声明呈现并原样传递；local 使用空数组。提供方 ID 原样采用脚本声明的键，回调的 `source` 使用同一个值。目录来源与播放来源通过相同的提供方 ID 配对。回调收到 `{ source, action, info }`，其中 `info.musicInfo` 保持目录传入的 `publicMusicInfo` 对象以及字段类型。`musicUrl` 另含 `info.type`，在线来源取选定音质，local 取 `null`。`musicUrl` 返回[播放地址或资源对象](#播放地址与缓存)或[音频流](#脚本音频流)，`pic` 返回地址字符串，`lyric` 返回歌词对象。

## HTTP 与数据工具

`moonwake.request` 和 `lx.request` 使用相同签名 `request(url, options, callback)`，返回取消函数。回调签名为 `(error, response, body)`，`response` 提供 `statusCode`、`headers` 和同一 `body`。HTTP 状态码随响应交给扩展处理。传输、解码、超时和取消错误交给回调的第一个参数。

请求可指定 `method`、字符串 `headers` 和毫秒 `timeout`。从 1.6 起，`moonwake.request` 和 `lx.request` 均可指定 `responseType: 'arraybuffer'` 获取原始的 `ArrayBuffer`，跳过文本和 JSON 解析。请求体选用 `body`、URL 编码 `form` 或 multipart `formData`。原始 body 支持字符串、字节和 JSON 对象。multipart 字段支持文本、字节或 `{ value, options: { filename, contentType } }`。默认情况下，Moonwake API 的响应按 Content-Type 解析，JSON 转为对象或值，文本、XML 和无类型响应按 UTF-8 解码，其他类型返回 Uint8Array。兼容 API 将正文解码为 UTF-8 字符串，尝试 JSON 解析，无法解析时保留文本，与兼容脚本的返回约定一致。兼容脚本的 `timeout` 指定响应等待时间；未指定时请求覆盖宿主的剩余工作期限，工作期限见[运行环境与资源限制](#运行环境与资源限制)。扩展自行处理 HTTP 状态，最终执行失败时附上最近一次失败响应的 HTTP 状态码。

HTTPS 使用独立的 NSURLSession 临时会话，遵循系统 ATS、证书校验和代理设置。扩展的网络权限默认遵循系统 ATS（含本地网络规则）。在 Settings → Music Sources → Extensions 选中扩展，打开“…”菜单并勾选 **Allow HTTP**，即可为该扩展的请求和音频地址启用 HTTP，包括从 HTTPS 重定向到 HTTP 的情况。HTTP 会明文传输地址中的查询参数和响应内容，仅对可信扩展开启。

Moonwake 最多跟随 10 次重定向，HTTP 和 HTTPS 共用这一上限。协议、主机名或有效端口发生变化时，下一跳只允许 GET 或 HEAD，并且只从上一跳沿用 `Accept`、`Accept-Encoding`、`Range` 和 `If-Range`。例如，POST 收到 302 后可转为 GET，收到 307 后若需要向另一来源转发请求体，Moonwake 会终止请求。

**Allow HTTP** 默认关闭。宿主在执行任务前按扩展读取权限，脚本清单、请求选项和返回结果均无法授予权限。检查新包时使用默认权限，替换和回退时保留已有设置。WebDAV 使用连接自身的网络策略，内置元数据请求遵循系统 ATS 并允许本地网络。获准的 HTTP 请求通过 macOS 系统 curl 传输，支持系统手动 HTTP/SOCKS 代理及其例外列表。配置自动代理（PAC 或自动发现）时，HTTP 兼容路径会返回相应的错误提示。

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

每项工作使用独立进程，同时最多运行 2 个进程，每进程最多 4 个 HTTP 请求。单个脚本上限 2 MiB，JSON 与单次 HTTP 内容上限 8 MiB，解压上限 16 MiB，父进程同时监督常驻内存（RSS）和操作系统计入进程的物理内存占用（含压缩或换出的私有页）。父进程每 5 ms 采样一次，发现任一指标超过 256 MiB 后终止进程；采样与调度间隔内可能短暂超限。普通工作和音频流首批字节的等待期限均为 20 秒。每次收到音频字节后，等待下一批数据的期限更新为 20 秒。音频流使用独立二进制通道，总大小受音频缓存预算约束，单次 HTTP 请求仍受 8 MiB 限制。输入脚本按精确字节校验摘要，替换后须重新导入。返回的 JSON 最多嵌套 64 层，每个对象最多 512 个字段，整个结果最多包含 65,536 个节点。容器、属性名和标量各计一个节点。整数范围为有符号 64 位，浮点数须有限。
