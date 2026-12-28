(function install(host, rawScript, job) {
    'use strict'
    const limit = 8 * 1024 * 1024
    const check = (condition, message) => { if (!condition) throw Error(message) }
    const record = value => value !== null && typeof value === 'object' && !Array.isArray(value)
    const string = (value, max, name) => {
        check(typeof value === 'string' && value.length <= max, 'Invalid ' + name)
        return value
    }
    const encoding = name => String(name || 'utf8').toLowerCase().replace('utf-8', 'utf8')
    const bytes = (value, format, length) => {
        if (typeof value === 'string') return host.encode(value, encoding(format))
        if (value instanceof ArrayBuffer) return new Uint8Array(value, format, length)
        check(Array.isArray(value) || (ArrayBuffer.isView(value) && !(value instanceof DataView)), 'Expected byte array')
        check(value.length <= 16 * 1024 * 1024, 'Byte array exceeds 16 MiB')
        return new Uint8Array(value)
    }
    const view = value => value instanceof Uint8Array ? value : bytes(value)
    const utils = {
        buffer: { from: bytes, bufToString: (data, format) => host.decode(view(data), encoding(format)) },
        crypto: {
            aesEncrypt: (data, mode, key, iv) => host.aes(view(data), mode, view(key), iv == null ? new Uint8Array() : view(iv)),
            md5: data => host.md5(view(data)), randomBytes: size => host.random(size),
            rsaEncrypt: (data, key) => host.rsa(view(data), key)
        },
        zlib: { inflate: async data => host.zlib(view(data), true), deflate: async data => host.zlib(view(data), false) }
    }
    const bodyBytes = data => typeof data === 'string' ? bytes(data) :
        data instanceof ArrayBuffer || ArrayBuffer.isView(data) ? view(data) : bytes(JSON.stringify(data))
    function multipart(fields, boundary) {
        const chunks = []
        let size = 0
        const add = part => {
            const data = bodyBytes(part)
            size += data.length
            check(size <= limit, 'Multipart request exceeds 8 MiB')
            chunks.push(data)
        }
        const safe = value => {
            check(typeof value === 'string' && value.length <= 256 && !/[\r\n"\\]/.test(value), 'Invalid multipart field')
            return value
        }
        for (const [key, entry] of Object.entries(fields)) {
            const file = record(entry) && Object.hasOwn(entry, 'value')
            const options = file ? (entry.options || {}) : {}
            const filename = options.filename ? '; filename="' + safe(options.filename) + '"' : ''
            add('--' + boundary + '\r\nContent-Disposition: form-data; name="' + safe(key) + '"' + filename + '\r\n')
            if (options.contentType) add('Content-Type: ' + safe(options.contentType) + '\r\n')
            add('\r\n')
            add(file ? entry.value : entry)
            add('\r\n')
        }
        add('--' + boundary + '--\r\n')
        const result = new Uint8Array(size)
        let offset = 0
        for (const chunk of chunks) { result.set(chunk, offset); offset += chunk.length }
        return result
    }
    const catalogueActions = ['search','playlist','collections','artist','album','details']
    const catalogueJob = catalogueActions.includes(job.action)
    let lastFailedHttpStatus, actionRequests = 0, resumeAt = 0
    const remainingDelay = () => resumeAt ? Math.max(0, Math.ceil((resumeAt - host.now()) / 1000)) : 0
    function reportRateLimit(seconds = 30) {
        if (catalogueJob && Number.isFinite(seconds) && seconds > 0)
            resumeAt = Math.max(resumeAt, host.now() + Math.min(86400, Math.ceil(seconds)) * 1000)
    }
    const delayFor = value => {
        const text = String(value ?? '').trim()
        const seconds = /^\d+$/.test(text) ? Number(text) : (Date.parse(text) - Date.now()) / 1000
        return Number.isFinite(seconds) ? Math.min(86400, Math.max(0, Math.ceil(seconds))) : 0
    }
    function request(url, options, callback, lxResponse = false) {
        check(typeof callback === 'function', 'Expected an HTTP callback')
        // Optional requests can fail while the extension still has a usable page.
        if (remainingDelay()) {
            const error = Object.assign(Error('Catalogue requests paused.'), { rateLimited:true })
            Promise.resolve().then(() => callback(error, null, null)).catch(failed)
            return () => {}
        }
        options = options || {}
        const headers = Object.assign(Object.create(null), options.headers || {})
        const setType = type => {
            if (!Object.keys(headers).some(k => k.toLowerCase() === 'content-type')) headers['Content-Type'] = type
        }
        let body = new Uint8Array()
        check(['form','formData','body'].filter(k => options[k] != null).length <= 1, 'Choose one HTTP request body')
        if (options.form) {
            const escape = value => encodeURIComponent(value).replace(/%20/g, '+')
            body = bytes(Object.entries(options.form).map(([k,v]) => escape(k) + '=' + escape(v)).join('&'))
            setType('application/x-www-form-urlencoded')
        } else if (options.formData) {
            const boundary = 'Moonwake-' + utils.buffer.bufToString(utils.crypto.randomBytes(12), 'hex')
            body = multipart(options.formData, boundary)
            setType('multipart/form-data; boundary=' + boundary)
        } else if (options.body != null) {
            body = bodyBytes(options.body)
            if (record(options.body) && !ArrayBuffer.isView(options.body) && !(options.body instanceof ArrayBuffer))
                setType('application/json')
        }
        const timeout = lxResponse ? (options.timeout ?? 60000) : (options.timeout ?? 10000)
        const binaryResponse = options.responseType === 'arraybuffer'
        const duringAction = started
        if (duringAction) ++actionRequests
        const id = host.http(JSON.stringify({ url, headers, method: options.method || 'GET', timeout }), body,
            (error, statusCode, responseHeaders, data) => {
                if (error) {
                    const transportError = Error(error)
                    try { return callback(transportError, null, null) }
                    catch (callbackError) {
                        if (callbackError === transportError) throw callbackError
                        throw Error(error + ' Source HTTP callback failed: ' + errorText(callbackError))
                    }
                }
                if (duringAction && statusCode >= 400) lastFailedHttpStatus = statusCode
                if (statusCode === 429 || statusCode === 503) {
                    const hint = Object.entries(responseHeaders).find(([k]) => k.toLowerCase() === 'retry-after')
                    reportRateLimit(delayFor(hint?.[1]) || (statusCode === 429 ? 30 : 0))
                }
                const type = Object.entries(responseHeaders).find(([k]) => k.toLowerCase() === 'content-type')?.[1] || ''
                let content = data
                try {
                    if (binaryResponse) content = data.buffer
                    else if (lxResponse) {
                        content = utils.buffer.bufToString(data)
                        try { content = JSON.parse(content) } catch (_) {}
                    } else if (/json/i.test(type)) content = JSON.parse(utils.buffer.bufToString(data))
                    else if (/^text\/|xml|javascript|urlencoded/i.test(type) || !type) content = utils.buffer.bufToString(data)
                } catch (err) { return callback(err, null, null) }
                callback(null, { statusCode, headers: responseHeaders, body: content }, content)
            })
        return () => host.cancel(id)
    }

    const EVENT_NAMES = Object.freeze({ inited:'inited', request:'request', updateAlert:'updateAlert' })
    const header = { name:'', description:'', version:'', author:'', homepage:'' }
    const comment = /^\s*\/\*([\s\S]*?)\*\//.exec(rawScript)
    if (comment) for (const line of comment[1].split(/\r?\n/)) {
        const match = /^\s*\*?\s*@(name|description|version|author|homepage)\s+(.+?)\s*$/.exec(line)
        if (match) header[match[1]] = match[2]
    }
    const actions = [...catalogueActions,'lyrics','artwork','resolve']
    const accountActions = Object.freeze(['login','account','playlists','liked','daily','recommendations','logout'])
    const lxActions = { musicUrl:'resolve', lyric:'lyrics', pic:'artwork' }
    const binary = value => value instanceof Uint8Array || value instanceof ArrayBuffer
    const iterable = value => typeof value?.[Symbol.asyncIterator] === 'function'
        || (typeof value === 'object' && typeof value?.[Symbol.iterator] === 'function')
    async function playbackResource(value) {
        if (typeof value === 'string') return { url:value }
        check(record(value), 'The source did not return a playback resource.')
        check(!value.ekey && !value.qmc2_ekey, 'This source returned protected audio that Moonwake cannot play.')
        const direct = binary(value) || iterable(value)
        if (!direct && !Object.hasOwn(value, 'stream')) return value
        check(host.beginAudio && !('url' in value) && !('headers' in value), 'Expected a single playback URL or audio stream.')
        const stream = direct ? value : value.stream
        const single = binary(stream)
        check(single || iterable(stream), 'Expected an audio byte stream.')
        const sizeBytes = value.sizeBytes === undefined && single ? stream.byteLength : value.sizeBytes
        check(sizeBytes === undefined || (Number.isSafeInteger(sizeBytes) && sizeBytes > 0), 'Invalid audio stream length.')
        host.beginAudio(serialize({value:{sizeBytes, mimeType:value.mimeType, version:value.version}, updateLog, updateUrl}))
        const write = chunk => {
            check(binary(chunk), 'Audio chunks must be Uint8Array or ArrayBuffer.')
            const data = view(chunk)
            for (let i = 0; i < data.byteLength; i += host.audioChunk)
                host.writeAudio(data.subarray(i, i + host.audioChunk))
        }
        if (single) write(stream)
        else for await (const chunk of stream) write(chunk)
        return true
    }
    const accountAdapters = new Map()
    function checkAuthorization(auth) {
        check(record(auth), 'Missing account authorization')
        for (const step of ['start', 'poll', 'refresh']) {
            if (step === 'refresh' && !Object.hasOwn(auth, step)) continue
            const spec = auth[step]
            check(record(spec) && typeof spec.path === 'string' && /^\/(?!\/)/.test(spec.path)
                && !(Object.hasOwn(spec, 'json') && Object.hasOwn(spec, 'form')),
                'Invalid account ' + step + ' request')
            for (const key of ['form','json','fields','states']) {
                if (Object.hasOwn(spec, key)) check(record(spec[key]), 'Invalid account ' + key)
            }
            if (step !== 'start') check(typeof spec.secretField === 'string'
                && /^[A-Za-z0-9_.-]{1,128}$/.test(spec.secretField)
                && !Object.hasOwn(spec.form || spec.json || {}, spec.secretField), 'Expected a host-supplied field')
        }
    }
    let manifest, handler, lxHandler, updateLog, updateUrl, failure, started = false, outcome
    const optional = (value,max,field) => value == null ? '' : string(value,max,field)
    const list = (values, options, label) => {
        check(Array.isArray(values) && values.length <= 32, 'Invalid ' + label)
        const unique = new Set()
        for (const v of values) {
            check(typeof v === 'string' && /^[A-Za-z0-9_.~-]{1,128}$/.test(v) && (!options || options.includes(v))
                && !unique.has(v), 'Invalid ' + label)
            unique.add(v)
        }
        return [...unique]
    }
    function playlistWebsite(web) {
        const fields = ['page','routes','idPrefix','listClass','libraryPage','dailyPage','likedPage','savedPage',
            'idFormat','loginClass','trackRoutes',
            'loginButtonClass','scanButtonClass','loginPanelClass','libraryLinkClass','paginationClass']
        check(record(web) && Object.keys(web).every(k => fields.includes(k)), 'Invalid playlist website')
        const routes = values => {
            check(Array.isArray(values) && values.length <= 8, 'Invalid website routes')
            return values.map(route => string(route, 256, 'website route'))
        }
        return {
            page:string(web.page, 256, 'start path'),
            routes:routes(web.routes),
            idPrefix:optional(web.idPrefix, 64, 'playlist prefix'),
            listClass:optional(web.listClass, 64, 'playlist group'),
            libraryPage:optional(web.libraryPage, 256, 'library path'),
            dailyPage:optional(web.dailyPage, 256, 'daily picks path'),
            likedPage:optional(web.likedPage, 256, 'liked songs path'),
            savedPage:optional(web.savedPage, 256, 'saved playlists path'),
            idFormat:optional(web.idFormat, 32, 'playlist ID format'),
            loginClass:optional(web.loginClass, 64, 'login marker'),
            loginButtonClass:optional(web.loginButtonClass, 64, 'loginButtonClass'),
            scanButtonClass:optional(web.scanButtonClass, 64, 'scanButtonClass'),
            loginPanelClass:optional(web.loginPanelClass, 64, 'loginPanelClass'),
            libraryLinkClass:optional(web.libraryLinkClass, 64, 'libraryLinkClass'),
            paginationClass:optional(web.paginationClass, 64, 'paginationClass'),
            trackRoutes:Object.hasOwn(web, 'trackRoutes') ? routes(web.trackRoutes) : []
        }
    }
    function accountCapabilities(values, { adapted, website }) {
        const required = ['login', 'playlists', 'logout']
        const result = list(values, accountActions, 'account capabilities')
        check(required.every(name => result.includes(name)), 'Account capabilities require login, playlists and logout')
        if (website) {
            check(!result.includes('account') && !result.includes('recommendations'), 'Unsupported website account capabilities')
            check(!result.includes('liked') || website.likedPage || website.listClass, 'Liked songs require a page or playlist group')
            check(!website.likedPage || result.includes('liked'), 'Declare liked to use likedPage')
            check(result.includes('daily') === Boolean(website.dailyPage), 'Declare daily and dailyPage together')
        } else if (!adapted) check(result.length === required.length, 'Unsupported device account capabilities')
        return result
    }
    function register(protocol, info, fn) {
        if (manifest) { failure = 'Duplicate or ambiguous source registration'; throw Error(failure) }
        check(record(info) && typeof fn === 'function', 'Invalid source manifest or handler')
        check(Array.isArray(info.providers) && info.providers.length && info.providers.length <= 64, 'Invalid providers')
        const ids = new Set()
        const providers = info.providers.map(p => {
            check(record(p) && typeof p.id === 'string' && /^[A-Za-z0-9_.~-]{1,128}$/.test(p.id) && !ids.has(p.id),
                'Invalid or duplicate provider')
            ids.add(p.id)
            const supported = list(p.actions, actions, 'provider actions')
            check(supported.length, 'Provider must declare actions')
            const name = string(p.name, 256, 'provider name')
            check(name.trim(), 'Missing provider name')
            const provider = { id:p.id, name, actions:supported, qualities:list(p.qualities ?? [], null, 'provider qualities') }
            if (Object.hasOwn(p, 'account')) {
                const account = p.account
                check(protocol === 'moonwake1' && record(account)
                    && Object.keys(account).every(k => ['serviceUrl', 'clientId', 'scope', 'adapter', 'website', 'capabilities'].includes(k)),
                    'Invalid account declaration')
                const adapted = Object.hasOwn(account, 'adapter')
                const website = Object.hasOwn(account, 'website')
                if (website) check(!adapted && !Object.hasOwn(account, 'clientId') && !Object.hasOwn(account, 'scope'),
                    'Invalid playlist website')
                if (adapted) {
                    const a = account.adapter
                    check(record(a) && typeof a.request === 'function' && typeof a.map === 'function',
                        'Account adapter requires authorization, request and map')
                    checkAuthorization(a.authorization)
                    accountAdapters.set(p.id, a)
                }
                provider.account = {
                    serviceUrl:string(account.serviceUrl, 2048, 'account service URL'),
                    clientId:(adapted || website) && !Object.hasOwn(account,'clientId') ? '' : string(account.clientId, 256, 'public client ID'),
                    scope:Object.hasOwn(account, 'scope') ? string(account.scope, 512, 'account scope') : '',
                    adapted
                }
                if (website) provider.account.website = playlistWebsite(account.website)
                if (Object.hasOwn(account, 'capabilities'))
                    provider.account.capabilities = accountCapabilities(account.capabilities, provider.account)
            }
            return provider
        })
        const name = string(info.name, 256, 'source name')
        check(name.trim(), 'Missing source name')
        manifest = { protocol, name, author:optional(info.author,256,'author'), version:optional(info.version,128,'version'),
            description:optional(info.description,4096,'description'), homepage:optional(info.homepage,2048,'homepage'), providers }
        handler = fn
    }
    globalThis.moonwake = Object.freeze({ version:host.apiVersion, accountActions, request, reportRateLimit, utils,
        register:(info,fn) => register('moonwake1', info, fn) })
    globalThis.lx = Object.freeze({
        version:'2.0.0', env:'desktop', currentScriptInfo:Object.freeze({ ...header, rawScript }), EVENT_NAMES,
        request:(url, options, callback) => request(url, options, callback, true), utils,
        on(event, fn) {
            check(event === EVENT_NAMES.request && typeof fn === 'function' && !lxHandler, 'Invalid or duplicate LX request handler')
            lxHandler = fn
        },
        send(event, payload) {
            if (event === EVENT_NAMES.updateAlert) {
                check(updateLog === undefined && typeof payload?.log === 'string', 'Invalid or duplicate LX update alert')
                updateLog = payload.log.slice(0,1024)
                updateUrl = optional(payload.updateUrl,1024,'update URL')
                return
            }
            check(event === EVENT_NAMES.inited && record(payload?.sources), 'Invalid LX initialization')
            const providers = Object.entries(payload.sources).map(([key,p]) => {
                check(p?.type === 'music', 'Invalid LX provider type')
                check(!Object.hasOwn(p, 'account'), 'Account access requires a Moonwake provider')
                const declared = list(p.actions, Object.keys(lxActions), 'LX actions')
                const qualities = list(p.qualitys, key === 'local' ? [] : null, 'LX qualities')
                return { id:key, name:p.name || key, actions:declared.map(a => lxActions[a]), qualities }
            })
            register('lxDesktop', { ...header, providers }, async ({ provider, action, params }) => {
                const legacyAction = Object.keys(lxActions).find(k => lxActions[k] === action)
                const info = { musicInfo:params.publicMusicInfo }
                check(record(info.musicInfo), 'LX requires publicMusicInfo from catalogue details')
                if (action === 'resolve') info.type = provider === 'local' ? null : params.quality
                const response = lxHandler({ source:provider, action:legacyAction, info })
                check(typeof response?.then === 'function', 'LX handler must return a Promise')
                const value = await response
                if (action === 'artwork') return { url:optional(value,16384,'LX artwork URL') }
                return value
            })
        }
    })
    const consoleMethods = ['assert','clear','debug','error','info','log','table','trace','warn','dir','dirxml',
        'count','countReset','group','groupCollapsed','groupEnd','time','timeLog','timeEnd']
    globalThis.console = Object.freeze(Object.fromEntries(consoleMethods.map(name => [name, () => {}])))
    const timers = new Map()
    let nextTimerId = 1
    globalThis.setTimeout = (callback, delay, ...args) => {
        check(typeof callback === 'function', 'Expected a timer callback')
        const id = nextTimerId++
        timers.set(id, { callback, args, due:host.now() + Math.max(0, Number(delay) | 0) })
        return id
    }
    globalThis.clearTimeout = id => { timers.delete(Number(id) | 0) }
    const runTimers = () => {
        const now = host.now()
        // Snapshot IDs so callbacks can cancel peers and schedule work for the next poll.
        const ready = [...timers].filter(([,timer]) => timer.due <= now)
            .sort((a,b) => a[1].due - b[1].due).map(([id]) => id)
        for (const id of ready) {
            const timer = timers.get(id)
            if (!timer) continue
            timers.delete(id)
            const { callback, args } = timer
            callback(...args)
        }
    }
    const errorText = e => String(e?.message || e || 'Source script failed').slice(0,1024)
    const failed = error => {
        failure = errorText(error)
        if (Number.isFinite(error?.retryAfterSeconds)) reportRateLimit(error.retryAfterSeconds)
        if (error?.rateLimited === true && !resumeAt) reportRateLimit()
    }
    const serialize = value => {
        const text = JSON.stringify(value)
        check(typeof text === 'string' && text.length <= limit, 'Source result exceeds 8 MiB')
        return text
    }
    const failedResult = () => {
        // A multi-request resolver can recover from a missing resource and fail for another reason.
        if (job.action === 'resolve' && actionRequests === 1 && lastFailedHttpStatus === 410) {
            // The player supplies the source name. Keep the extension's own error intact within the envelope limit.
            const hint = 'The requested playback resource is gone (HTTP 410). '
                + 'Update the extension or choose another playback source in Music Sources.\n'
            return JSON.stringify({ error:hint + failure.slice(0, 1024 - hint.length), retryAfterSeconds:remainingDelay() })
        }
        const suffix = lastFailedHttpStatus === undefined ? '' : ' Last failed source response: HTTP ' + lastFailedHttpStatus + '.'
        return JSON.stringify({ error:failure.slice(0, 1024 - suffix.length) + suffix, retryAfterSeconds:remainingDelay() })
    }
    async function adaptAccount(provider, params) {
        const adapter = accountAdapters.get(provider.id)
        check(provider.account?.adapted && adapter, 'Account adapter unavailable')
        const {step, ...input} = params
        if (step === 'authorization') return adapter.authorization
        const { capabilities } = provider.account
        check(input.action === 'playlist' || (capabilities
            ? input.action !== 'login' && input.action !== 'logout' && capabilities.includes(input.action)
            : input.action === 'collections'), 'Undeclared account action')
        if (step === 'request') return adapter.request(input)
        if (step === 'map') return adapter.map(input)
        throw Error('Unknown account operation')
    }
    return function poll() {
        if (!failure && outcome === undefined) runTimers()
        if (failure) { timers.clear(); return failedResult() }
        if (manifest && !started) {
            started = true
            try {
                check(manifest.protocol !== 'lxDesktop' || lxHandler, 'Missing LX request handler')
                if (!job.action) outcome = serialize({ value:manifest, updateLog, updateUrl })
                else {
                    const p = manifest.providers.find(p => p.id === job.provider)
                    const account = job.action === '$account' && manifest.protocol === 'moonwake1' && p?.account?.adapted
                    check(job.protocol === manifest.protocol && (account || p?.actions.includes(job.action)), 'Undeclared source action')
                    if (job.action === 'resolve' && job.params.quality) check(p.qualities.includes(job.params.quality), 'Undeclared source quality')
                    if (manifest.protocol === 'lxDesktop' && job.provider !== 'local' && job.action === 'resolve')
                        check(p.qualities.includes(job.params.quality), 'Choose a declared LX playback quality')
                    const reply = account ? adaptAccount(p, job.params)
                        : handler({ provider:job.provider, action:job.action, params:job.params })
                    check(typeof reply?.then === 'function', 'Source handler must return a Promise')
                    Promise.resolve(reply).then(async value => {
                        if (job.action === 'resolve') value = await playbackResource(value)
                        check(value !== undefined, 'Source handler returned no result')
                        outcome = serialize({ value, updateLog, updateUrl, retryAfterSeconds:remainingDelay() || undefined })
                    }).catch(failed)
                }
            } catch (error) { failed(error) }
        }
        if (failure) { timers.clear(); return failedResult() }
        if (outcome !== undefined) timers.clear()
        return outcome
    }
})
