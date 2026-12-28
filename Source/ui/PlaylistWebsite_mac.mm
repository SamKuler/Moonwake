#include "OnlineMusicPanel.h"
#include "i18n/TranslationManager.h"
#include "PlaylistWebsite_mac.h"
#include "app/PlayerController.h"
#include "skin/SkinSession.h"
#include "ui/JuceSkinAdapter.h"
#include "sources/WebsiteSession.h"
#include <algorithm>
#include <iterator>

void WebsiteSession::remove (const juce::String& profileID, std::function<void (juce::Result)> completion)
{
    if (@available (macOS 14.0, *))
    {
        // Removal can be the first WebKit operation after relaunch. Initialise its
        // main run loop before the website-store I/O queue dispatches completion.
        static dispatch_once_t ready;
        dispatch_once (&ready, ^{ (void) [WKWebsiteDataStore nonPersistentDataStore]; });
        NSUUID* identifier = [[NSUUID alloc] initWithUUIDBytes:juce::Uuid (profileID).getRawData()];
        [WKWebsiteDataStore removeDataStoreForIdentifier:identifier completionHandler:^(NSError* error)
        {
            completion (error ? juce::Result::fail (I18n::tr ("library.webkitDataRemovalFailed")) : juce::Result::ok());
        }];
        return;
    }
    completion (juce::Result::ok());
}

namespace
{
NSString* native (const juce::String& value) { return [NSString stringWithUTF8String:value.toRawUTF8()]; }

// The extension supplies path prefixes and class names. All interactions with the
// visible site are owned by the host and run in WebKit's isolated client world.
constexpr auto reader = R"JS(
if (location.origin !== new URL(origin).origin) return {}
const found = new Map()
const visible = el => !!el && el.getClientRects().length > 0
    && el.ownerDocument.defaultView.getComputedStyle(el).visibility === 'visible'
function cover(row) {
    if (!visible(row)) return ''
    function publicPath(raw) {
        if (!raw) return ''
        try {
            const url = new URL(raw, row.ownerDocument.baseURI)
            if (!['http:', 'https:'].includes(url.protocol) || url.username || url.password || url.port) return ''
            const path = 'https://' + url.hostname + url.pathname
            return path.length <= 2048 ? path : ''
        } catch { return '' }
    }
    for (const img of row.querySelectorAll('img')) {
        if (!visible(img)) continue
        const path = publicPath(img.dataset.src) || publicPath(img.dataset.original) || publicPath(img.currentSrc || img.src)
        if (path) return path
    }
    for (const el of [row, ...row.querySelectorAll('[style], [class*="cover"]')]) {
        if (!visible(el)) continue
        const bg = el.ownerDocument.defaultView.getComputedStyle(el).backgroundImage
        const path = publicPath(/^url\(["']?([^"']+)["']?\)$/.exec(bg)?.[1])
        if (path) return path
    }
    return ''
}
function add(id, name, category = '', tracks = [], artwork = '') {
    if (!id || !name) return
    const title = name.replace(/\s+/g, ' ').trim().slice(0,256)
    const previous = found.get(id)
    if (previous) {
        if (tracks.length) previous.tracks = tracks
        if (!previous.artwork) previous.artwork = artwork
    } else if (title && found.size < 1000) found.set(id, {id, name:title, category, tracks, artwork})
}
const valid = wordIDs ? /^[0-9A-Za-z_-]{1,128}$/ : /^[0-9]{1,32}$/
const pathOf = url => url.hash.startsWith('#/') ? url.hash.slice(1) : url.pathname + url.search
function onPage(url, path) {
    if (!path) return false
    const here = pathOf(url)
    const there = path.startsWith('/#/') ? path.slice(2) : path
    return here === there || here.startsWith(there + (there.includes('?') ? '&' : '?')) ||
        (there !== '/' && there.endsWith('/') && here.startsWith(there))
}
function match(url, prefixes, isTrack = false) {
    if (url.origin !== location.origin) return ''
    const path = pathOf(url)
    const route = prefixes.find(r => path.startsWith(r))
    if (!route) return ''
    const id = path.slice(route.length).split(/[/?&#]/, 1)[0]
    return (isTrack ? /^[A-Za-z0-9_-]{1,128}$/ : valid).test(id) && id !== 'undefined' && id !== 'null' && !/^0+$/.test(id) ? id : ''
}
const docs = []
for (const f of document.querySelectorAll('iframe')) {
    if (!visible(f)) continue
    const d = f.contentDocument
    if (d && d.location.origin === location.origin) docs.push(d)
}
docs.push(document)
const byClass = (doc, name) => name ? Array.from(doc.getElementsByClassName(name)) : []
function exposed(el) {
    if (!visible(el)) return false
    const r = el.getBoundingClientRect()
    const top = el.ownerDocument.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2)
    return !!top && el.contains(top)
}
const controlLabel = el => (el.getAttribute('aria-label') || el.title || el.innerText || '').replace(/\s+/g, ' ').trim()
const scanLabel = /扫码|扫一扫|扫描二维码|scan (?:the )?QR|QRコード(?:をスキャン|を読|でログイン)|QR\s*코드(?:를?\s*스캔|로?\s*로그인)|(?:escanea(?:r)?|iniciar sesión con) (?:el |un )?código QR|(?:scann(?:er|ez)|connexion par) (?:le |un )?code QR/i
const loginLabel = /登\s*录|sign in|log in|ログイン|サインイン|로그인|iniciar sesión|acceder|se connecter|(?:^|\s)connexion(?=$|\s|[:.!])/i
function reveal(name, label) {
    for (const group of byClass(document, name)) {
        for (const el of [group, ...group.querySelectorAll('span,a,button,[role="button"]')]) {
            const link = el.closest('a[href]')
            if (!exposed(el) || !label.test(el.innerText?.trim() || controlLabel(el)) || el.form || el.closest('form') ||
                el.querySelector('input,textarea,select') || (link && link.origin !== location.origin)) continue
            el.click()
            return true
        }
    }
    return false
}
if (libraryLinkClass && onPage(new URL(location.href), loginPage)) {
    for (const group of byClass(document, libraryLinkClass)) {
        for (const a of group.querySelectorAll('a[href]')) {
            if (!visible(a) || !/^(我的音乐|我的歌单|个人主页|我的主页|My Music|My playlists|マイミュージック|マイプレイリスト|自分のプレイリスト|내 음악|내 재생목록|내 플레이리스트|Mi música|Mis listas(?: de reproducción)?|Mis playlists|Ma musique|Mes playlists|Mes listes de lecture)$/i.test(a.innerText?.trim() || controlLabel(a))) continue
            const url = new URL(a.href)
            if (url.origin === location.origin && !url.username && !url.password && !url.search &&
                !url.hash && /^\/[A-Za-z0-9_/-]{1,255}$/.test(url.pathname) && url.pathname !== location.pathname)
                return {libraryLink:url.pathname}
        }
    }
}
if (loginPanelClass && onPage(new URL(location.href), loginPage)) {
    for (const panel of byClass(document, loginPanelClass)) {
        if (!exposed(panel) || !(loginLabel.test(panel.innerText) || scanLabel.test(panel.innerText) || /微信/.test(panel.innerText))) continue
        const r = panel.getBoundingClientRect()
        if (r.width >= 150 && r.height >= 120 && r.width <= 900 && r.height <= 700)
            return {loginPanel:true,code:{x:r.left,y:r.top,width:r.width,height:r.height}}
    }
    if (presentLogin && !globalThis.mwScanOpened)
        globalThis.mwScanOpened = reveal(scanButtonClass, /^(扫码登录(更安全)?|二维码登录|Scan QR code|QRコードでログイン|QRコードをスキャン|QR\s*코드(?:로 로그인| 스캔)|Escanear (?:el )?código QR|Iniciar sesión con (?:un )?código QR|Scanner (?:le )?code QR|Connexion par code QR)$/i)
    if (presentLogin && !globalThis.mwLoginOpened && !globalThis.mwScanOpened)
        globalThis.mwLoginOpened = reveal(loginButtonClass, new RegExp('^(?:' + loginLabel.source + ')$', 'i'))
}
// Keep the live sign-in challenge inside the provider's view. Only its position
// crosses the WebKit boundary, including the offset of a same-origin frame.
function signInCode() {
    if (!onPage(new URL(location.href), loginPage)) return null
    for (const doc of docs) {
        const frame = doc.defaultView.frameElement?.getBoundingClientRect()
        for (const canvas of doc.querySelectorAll('canvas')) {
            if (!visible(canvas)) continue
            const r = canvas.getBoundingClientRect()
            if (r.width < 96 || r.width > 256 || Math.abs(r.width - r.height) > 1) continue
            const scope = canvas.parentElement?.parentElement
            if (!scope || !scanLabel.test(scope.innerText)) continue
            const x = r.left + (frame?.left || 0), y = r.top + (frame?.top || 0)
            if (x >= 0 && y >= 0 && x + r.width <= innerWidth && y + r.height <= innerHeight)
                return {x, y, width:r.width, height:r.height}
        }
    }
    return null
}
const code = signInCode()
if (code) return {code}
// A provider with a user-specific library link must never import the home feed.
if (libraryLinkClass && expected && !libraryPage) return {}
const avatar = !!loginClass && docs.some(d => Array.from(d.getElementsByClassName(loginClass)).some(el =>
    visible(el) && (el.tagName === 'IMG' || Array.from(el.querySelectorAll('img')).some(visible)
        || d.defaultView.getComputedStyle(el).backgroundImage !== 'none')))
let inLibrary = false
let incomplete = false
let next, pageNumber = '', hasPrevious = false
for (const doc of docs) {
    const url = new URL(doc.location.href)
    const current = match(url, routes)
    const liked = onPage(url, likedPage)
    const daily = onPage(url, dailyPage)
    const saved = onPage(url, savedPage)
    const library = onPage(url, libraryPage)
    const groups = listClass ? Array.from(doc.getElementsByClassName(listClass)).filter(visible) : []
    const hasList = groups.length > 0
    // A hash navigation can precede the matching iframe by several frames.
    if (expected && !onPage(url, expected) && !(hasList && expected === libraryPage)) continue
    if (expected && doc === document && url.hash.startsWith('#/') && docs.length > 1 && !hasList) continue
    if (hasList || library || saved || liked || daily) inLibrary = true
    const category = saved ? 'Saved' : (library ? 'Created' : '')
    const rowName = row => {
        const name = Array.from(row.querySelectorAll('[itemprop="name"],[role="heading"],h2,h3,h4')).find(visible)
            || Array.from(row.querySelectorAll('[title]')).find(visible)
        return name?.innerText?.trim() || name?.title || row.title || row.innerText.trim().split('\n')[0]
    }
    if (hasList && !liked && !daily && !saved) {
        const rows = []
        for (const list of groups) {
            if (list.matches('li,[role="listitem"]')) rows.push(list)
            else for (const row of list.querySelectorAll('li,[role="listitem"]')) if (visible(row)) rows.push(row)
        }
        const selected = current || match(new URL(location.href),routes)
        const active = selected && rows.find(row => row.id.match(/[0-9]+/g)?.includes(selected))
        const parts = active && active.id.split(selected)
        for (const row of rows) {
            const matcher = row.dataset.matcher || ''
            const numbers = matcher.match(/[0-9]+/g) || []
            const idField = Object.keys(row.dataset).find(key => /^(global)?(collection|playlist)id$/i.test(key))
            let id = (idField && row.dataset[idField]) || row.dataset.id
                || matcher.match(/[?&]id=([0-9]{1,32})(?![0-9])/i)?.[1]
                || (numbers.length === 1 ? numbers[0] : null)
            if (!id && parts?.length === 2 && row.id.startsWith(parts[0]) && row.id.endsWith(parts[1]))
                id = row.id.slice(parts[0].length, row.id.length - parts[1].length)
            if (!id || !valid.test(id) || /^0+$/.test(id)) continue
            const name = rowName(row)
            const group = row.closest('.' + CSS.escape(listClass))?.querySelector('h2,h3')?.innerText || ''
            const kind = /^(我喜欢(的音乐)?|喜欢的歌曲|Liked Songs|お気に入りの曲|좋아요 표시한 곡|Canciones que me gustan|(?:Titres|Morceaux) aimés)$/i.test(name) ? 'Liked'
                : /收藏|saved|保存済み|저장한|guardadas|enregistrées/i.test(group) ? 'Saved'
                : /创建|created|作成した|만든|creadas|créées/i.test(group) ? 'Created' : ''
            add(prefix + id, name, kind, [], cover(row))
        }
    }
    const tracks = []
    const seenRows = new Set()
    const songPage = daily || liked
    for (const a of doc.querySelectorAll('a[href]')) {
        if (!visible(a) || !a.href || typeof a.href !== 'string') continue
        let target
        try { target = new URL(a.href) } catch { continue }
        if (songPage && trackRoutes.length) {
            const track = match(target, trackRoutes, true)
            if (track && !a.closest('aside,footer,nav')) {
                const row = a.closest('tr,li,[role="row"]') || a
                if (!seenRows.has(row)) { seenRows.add(row); tracks.push(track) }
            }
        }
        if (songPage || current || (expected && hasList)) continue
        const id = match(target, routes)
        if (id) add(prefix + id, a.title || a.innerText || a.querySelector('img')?.alt, category, [], cover(a) || cover(a.closest('li,[role="listitem"]')))
    }
    if (tracks.length > 10000) { incomplete = true; continue }
    if (daily || liked) {
        if (tracks.length) add(daily ? 'web.daily' : 'web.liked', daily ? 'Daily picks' : 'Liked songs', daily ? 'Daily picks' : 'Liked',
            tracks, cover(seenRows.values().next().value))
    } else if (current && !expected) {
        const main = doc.querySelector('main,[role="main"]') || doc
        const heading = Array.from(main.querySelectorAll('h1,[role="heading"][aria-level="1"]')).find(visible)
            || Array.from(main.querySelectorAll('h2,[role="heading"]')).find(visible)
        add(prefix + current, heading?.innerText || doc.title)
    }
    if (found.size >= 1000) incomplete = true
    // Manual collection also needs paging metadata. Never advance the page
    // unless the automatic reader supplied an expected path.
    if (!found.size || (!expected && !tracks.length)) continue
    const pagers = new Set([...byClass(doc, paginationClass), ...doc.querySelectorAll('[class*="pagin"],[class*="page_nav"]')])
    const groupsNav = new Set([...pagers, ...doc.querySelectorAll('nav,[role="navigation"]')])
    const explicitNext = /^(下一页|Next page|次のページ|다음 페이지|Página siguiente|Siguiente página|Page suivante)\s*[>›»]?$/i
    const nextLabel = /^(Next|次へ|다음|Siguiente|Suivante?)\s*[>›»]?$/i
    const prevLabel = /^(上一页|Prev(?:ious)?(?: page)?|前へ|前のページ|이전(?: 페이지)?|(?:Página )?anterior|(?:Page )?précédente?|[<‹«])$/i
    const disabled = el => el.matches(':disabled,[aria-disabled=true],.disabled,[class*="disable"]')
    const candidates = new Set(doc.querySelectorAll('[rel~="next"]'))
    let unresolved = false
    for (const nav of groupsNav) {
        if (!visible(nav)) continue
        const current = nav.querySelector('[aria-current=page],.current,.active,.current_page')
        const number = visible(current) && /^\d+$/.test(current.innerText.trim()) ? current.innerText.trim() : ''
        if (number && !pageNumber) pageNumber = number
        const pager = pagers.has(nav) || number || /pagination|分页|ページ送り|페이지 이동|paginación/i.test(nav.getAttribute('aria-label') || '')
        for (const el of nav.querySelectorAll('a,button,[role="button"]')) {
            if (!visible(el) || disabled(el) || current?.contains(el)) continue
            const title = controlLabel(el)
            if (el.matches('[rel~="prev"]') || (pager && prevLabel.test(title))) { hasPrevious = true; continue }
            if (explicitNext.test(title) || (pager && nextLabel.test(title)) ||
                (pager && el.matches('.next,[class$="_next"],[class$="-next"]') && /^[>›»→]?$/.test(title)))
                candidates.add(el)
            else if ((pager || nextLabel.test(title) || /^[>›»→]$/.test(el.innerText?.trim())) && !prevLabel.test(title)
                && !(number && /^\d+$/.test(title) && +title <= +number))
                unresolved = true
        }
    }
    for (const el of doc.querySelectorAll('[aria-label],.next')) {
        const label = controlLabel(el)
        if (explicitNext.test(label)) candidates.add(el)
        // Some providers expose just a standalone Next anchor. Do not confuse
        // player controls or links to other feeds with a new page of this feed.
        else if (el.matches('a.next[href]') && nextLabel.test(label) && visible(el) &&
                 !disabled(el) && !el.matches('[rel~="prev"]') && !candidates.has(el)) {
            try {
                const target = new URL(el.href)
                const path = pathOf(url)
                const destination = pathOf(target)
                if (target.origin === url.origin && destination !== path &&
                    destination.split('?')[0] === path.split('?')[0]) candidates.add(el)
                else incomplete = true
            } catch { incomplete = true }
        }
    }
    let resolved = false
    for (const el of candidates) {
        if (!visible(el) || disabled(el) || el.matches('[rel~="prev"]')) continue
        if (el.form || el.closest('form') || !el.matches('a,button,[role="button"]') ||
            (el.href && el.origin !== location.origin && !/^javascript:(;|void\(0\);?)$/i.test(el.href))) {
            incomplete = true
            continue
        }
        next = el
        resolved = true
        break
    }
    if (unresolved && !resolved) incomplete = true
    if (!pageNumber && tracks.length) {
        // Use only an explicit page number, never export URL parameters or login data.
        const query = new URL(pathOf(url), location.origin).searchParams
        for (const key of ['page', 'pageNo', 'pageNumber', 'pageIndex', 'p']) {
            const number = query.get(key)
            if (/^[1-9]\d{0,5}$/.test(number)) { pageNumber = number; break }
        }
    }
}
if (expected && advance && next && !incomplete) { next.click(); return {advanced:true} }
return {entries:Array.from(found.values()), avatar, inLibrary, incomplete, hasNext:!!next, hasPrevious, pageNumber}
)JS";

NSArray<NSString*>* strings (const juce::StringArray& values)
{
    NSMutableArray* array = [NSMutableArray array];
    for (const auto& value : values) [array addObject:native (value)];
    return array;
}
}

void PlaylistWebsite::inspect (WKWebView* view, const MusicSourceAccount& account, const juce::String& expectedPath,
                               std::function<void (Page)> completion, Step action)
{
    const auto& web = account.website;
    NSDictionary* args = @{ @"routes":strings (web.routes), @"trackRoutes":strings (web.trackRoutes),
        @"prefix":native (web.idPrefix), @"wordIDs":@(web.idFormat == "alphanumeric"), @"origin":native (account.serviceUrl),
        @"listClass":native (web.listClass), @"loginClass":native (web.loginClass), @"libraryPage":native (web.libraryPage),
        @"dailyPage":native (web.dailyPage), @"savedPage":native (web.savedPage), @"likedPage":native (web.likedPage),
        @"loginPage":native (web.page), @"expected":native (expectedPath),
        @"loginPanelClass":native (web.loginPanelClass), @"loginButtonClass":native (web.loginButtonClass),
        @"scanButtonClass":native (web.scanButtonClass), @"libraryLinkClass":native (web.libraryLinkClass),
        @"paginationClass":native (web.paginationClass), @"presentLogin":@(action == Step::presentLogin),
        @"advance":@(action == Step::advance) };
    [view callAsyncJavaScript:native (juce::String::fromUTF8 (reader)) arguments:args
                      inFrame:nil inContentWorld:WKContentWorld.defaultClientWorld
            completionHandler:^(id result, NSError* error)
    {
        Page page;
        if (! error && [result isKindOfClass:NSDictionary.class])
        {
            if (NSDictionary* code = result[@"code"]; [code isKindOfClass:NSDictionary.class])
                page.signInCode = NSMakeRect ([code[@"x"] doubleValue], [code[@"y"] doubleValue],
                                              [code[@"width"] doubleValue], [code[@"height"] doubleValue]);
            page.avatar = [result[@"avatar"] boolValue];
            page.loginPanel = [result[@"loginPanel"] boolValue];
            page.hasNext = [result[@"hasNext"] boolValue];
            page.hasPrevious = [result[@"hasPrevious"] boolValue];
            page.advanced = [result[@"advanced"] boolValue];
            if (NSString* number = result[@"pageNumber"]) page.pageNumber = juce::String::fromUTF8 (number.UTF8String);
            if (NSString* path = result[@"libraryLink"]) page.libraryLink = juce::String::fromUTF8 (path.UTF8String);
            page.inLibrary = [result[@"inLibrary"] boolValue];
            page.incomplete = [result[@"incomplete"] boolValue];
            for (NSDictionary* entry in result[@"entries"])
            {
                WebsitePlaylists::Item item;
                item.id = juce::String::fromUTF8 ([entry[@"id"] UTF8String]);
                item.name = juce::String::fromUTF8 ([entry[@"name"] UTF8String]);
                item.category = juce::String::fromUTF8 ([entry[@"category"] UTF8String]);
                item.previewArtworkUrl = juce::String::fromUTF8 ([entry[@"artwork"] UTF8String]);
                for (NSString* track in entry[@"tracks"]) item.tracks.add (juce::String::fromUTF8 (track.UTF8String));
                page.entries.push_back (std::move (item));
            }
        }
        else page.incomplete = true;
        completion (std::move (page));
    }];
}

bool PlaylistWebsite::needsSaveConfirmation (const WebsitePlaylists::Items& saved, const WebsitePlaylists::Items& incoming,
                                             bool freshProfile)
{
    // Switching accounts replaces all saved links, even those absent from the new selection.
    if (freshProfile) return ! saved.empty();
    // Within the same profile an empty track list only updates the link.
    for (const auto& item : incoming)
        if (! item.tracks.isEmpty())
            for (const auto& old : saved)
                if (item.id == old.id && item.tracks.size() < old.tracks.size()) return true;
    return false;
}

void PlaylistWebsite::Selection::merge (Page page, Mode mode)
{
    partial = partial || page.incomplete;
    const int number = page.pageNumber.length() <= 6 && page.pageNumber.containsOnly ("0123456789")
        ? page.pageNumber.getIntValue() : 0;
    for (auto& item : page.entries)
    {
        auto found = std::find_if (items.begin(), items.end(), [&] (const auto& old) { return old.id == item.id; });
        auto tracks = std::move (item.tracks);
        if (found == items.end())
        {
            if (items.size() >= 1000) { partial = true; break; }
            items.push_back (std::move (item));
            found = std::prev (items.end());
        }
        else if (item.previewArtworkUrl.isNotEmpty())
            found->previewArtworkUrl = std::move (item.previewArtworkUrl);
        if (tracks.isEmpty()) continue;

        // Remember automatic batches too. A partial refresh can hand the very
        // same page to the manual picker. Do not deduplicate individual tracks.
        auto& feed = feeds[found->id];
        auto& batches = feed.batches;
        const bool manual = mode == Mode::browse;
        feed.manual = feed.manual || manual;
        auto prior = batches.end();
        if (manual)
            prior = std::find_if (batches.begin(), batches.end(), [&] (const Batch& batch)
            {
                if (number > 0) return number == batch.number;
                return batch.number == 0 && batch.hasNext == page.hasNext && batch.hasPrevious == page.hasPrevious
                    && batch.tracks == tracks;
            });
        const int replaced = prior == batches.end() ? 0 : prior->tracks.size();
        if (found->tracks.size() - replaced + tracks.size() > 10000) { partial = true; continue; }
        Batch batch { number, page.hasPrevious, page.hasNext, std::move (tracks) };
        if (prior != batches.end())
        {
            if (prior->tracks != batch.tracks) partial = true; // the site changed during collection
            *prior = std::move (batch);
        }
        else batches.push_back (std::move (batch));

        if (! manual)
        {
            found->tracks.addArray (batches.back().tracks);
            continue;
        }
        if (std::all_of (batches.begin(), batches.end(), [] (const Batch& part) { return part.number > 0; }))
            std::stable_sort (batches.begin(), batches.end(), [] (const Batch& a, const Batch& b) { return a.number < b.number; });
        found->tracks.clear();
        for (const auto& part : batches) found->tracks.addArray (part.tracks);
    }
}

bool PlaylistWebsite::Selection::needsReview (const WebsitePlaylists::Items& saved) const
{
    if (partial || needsSaveConfirmation (saved, items, false)) return true;
    for (const auto& [id, feed] : feeds)
    {
        const auto& batches = feed.batches;
        // A user can switch to manual browsing before automatic paging finishes.
        if (! batches.empty() && batches.back().hasNext) return true;
        if (! feed.manual) continue;
        // Even a visible "page 1" can be a partial list while navigation is
        // loading. A single manual capture must not silently replace a snapshot.
        if (batches.size() == 1)
            for (const auto& old : saved)
                if (old.id == id && ! old.tracks.isEmpty() && old.tracks != batches.front().tracks) return true;
        for (size_t i = 0; i < batches.size(); ++i)
        {
            const auto& part = batches[i];
            if (part.number == 0)
            {
                // Without a page index, a pagination sequence cannot be verified.
                if (part.hasNext || part.hasPrevious || batches.size() > 1) return true;
            }
            else if (part.number != static_cast<int> (i + 1) || (i == 0 && part.hasPrevious)
                     || part.hasNext != (i + 1 < batches.size())) return true;
        }
    }
    return false;
}

// A viewport onto the site's own sign-in control. The same WebKit instance
// continues through approval, library sync and the optional full-page view.
@implementation MWWebsiteLoginView
{
    NSView* viewport;
    NSProgressIndicator* spinner;
    NSTextField* heading;
    NSRect code;
}
- (instancetype)initWithBrowser:(WKWebView*)view
{
    self = [super initWithFrame:NSZeroRect];
    if (!self) return nil;
    _browser = view;
    _compact = YES;
    viewport = [NSView new];
    viewport.clipsToBounds = YES;
    [viewport addSubview:view];
    [self addSubview:viewport];
    spinner = [NSProgressIndicator new];
    spinner.style = NSProgressIndicatorStyleSpinning;
    spinner.displayedWhenStopped = NO;
    [self addSubview:spinner];
    heading = [NSTextField labelWithString:native (I18n::tr ("library.scanToSignIn"))];
    heading.font = [NSFont preferredFontForTextStyle:NSFontTextStyleTitle2 options:@{}];
    heading.alignment = NSTextAlignmentCenter;
    [self addSubview:heading];
    [self showCode:NSZeroRect];
    return self;
}
- (void)showCode:(NSRect)rect
{
    if (! _compact) return;
    code = rect;
    heading.hidden = NSIsEmptyRect (code);
    if (NSIsEmptyRect (code)) [spinner startAnimation:nil];
    else [spinner stopAnimation:nil];
    self.needsLayout = YES;
}
- (void)showWebsite
{
    _compact = NO;
    [spinner stopAnimation:nil];
    heading.hidden = YES;
    self.needsLayout = YES;
}
- (void)showPanel:(NSRect)rect
{
    [self showCode:rect];
    heading.hidden = YES;
}
- (void)layout
{
    [super layout];
    if (! _compact)
    {
        viewport.frame = self.bounds;
        viewport.bounds = self.bounds;
        _browser.frame = viewport.bounds;
        return;
    }
    const auto cx = NSMidX (self.bounds), cy = NSMidY (self.bounds);
    spinner.frame = NSMakeRect (cx - 16, cy - 16, 32, 32);
    const auto region = heading.hidden ? NSIntegralRect (code) : NSIntegralRect (NSInsetRect (code, -12, -12));
    const auto titleSpace = ! heading.hidden && self.bounds.size.height >= region.size.height + 54 ? 48.0 : 0.0;
    heading.frame = NSMakeRect (0, cy + (region.size.height + titleSpace) / 2 - 32, self.bounds.size.width, titleSpace > 0 ? 32 : 0);
    const auto scale = NSIsEmptyRect (region) ? 1.0 : std::min ({ 1.0, NSWidth (self.bounds) / NSWidth (region),
                                                               NSHeight (self.bounds) / NSHeight (region) });
    const auto w = NSWidth (region) * scale, h = NSHeight (region) * scale;
    viewport.frame = NSMakeRect (std::round (cx - w / 2), std::round (cy - (h + titleSpace) / 2), w, h);
    viewport.bounds = NSMakeRect (0, 0, NSWidth (region), NSHeight (region));
    // WebKit reports top-left CSS coordinates. Keep a desktop viewport at 1:1.
    _browser.frame = NSMakeRect (-NSMinX (region), NSMaxY (region) - 760, 1100, 760);
}
@end

// The provider may open a separate sign-in window from a user gesture. Keep
// WebKit's opener intact and never run the playlist reader in this window.
@interface MWWebsiteSignInWindow : NSPanel <WKNavigationDelegate, WKUIDelegate>
@property (nonatomic, readonly) WKWebView* page;
- (instancetype)initWithConfiguration:(WKWebViewConfiguration*)config owner:(NSWindow*)owner;
@end

@implementation MWWebsiteSignInWindow
{
    NSTextField* address;
}
- (instancetype)initWithConfiguration:(WKWebViewConfiguration*)config owner:(NSWindow*)owner
{
    const auto size = owner.contentView.bounds.size;
    self = [super initWithContentRect:NSMakeRect (0, 0, std::min (size.width - 32, 840.0), std::min (size.height - 60, 620.0))
        styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
    if (!self) return nil;
    _page = [[WKWebView alloc] initWithFrame:NSZeroRect configuration:config];
    _page.navigationDelegate = self;
    _page.UIDelegate = self;
    address = [NSTextField labelWithString:native (I18n::tr ("library.loadingAction"))];
    address.lineBreakMode = NSLineBreakByTruncatingMiddle;
    auto* cancel = [NSButton buttonWithTitle:native (I18n::tr ("player.close")) target:self action:@selector(dismissSignIn:)];
    cancel.keyEquivalent = @"\033";
    auto* bar = [NSStackView stackViewWithViews:@[address, cancel]];
    bar.edgeInsets = NSEdgeInsetsMake (0, 12, 0, 12);
    [address setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSView* content = self.contentView;
    if (!content) return nil;
    for (NSView* item in @[bar, _page])
    {
        item.translatesAutoresizingMaskIntoConstraints = NO;
        [content addSubview:item];
    }
    [NSLayoutConstraint activateConstraints:@[
        [bar.topAnchor constraintEqualToAnchor:content.topAnchor],
        [bar.leadingAnchor constraintEqualToAnchor:content.leadingAnchor],
        [bar.trailingAnchor constraintEqualToAnchor:content.trailingAnchor],
        [bar.heightAnchor constraintEqualToConstant:42],
        [_page.topAnchor constraintEqualToAnchor:bar.bottomAnchor],
        [_page.leadingAnchor constraintEqualToAnchor:content.leadingAnchor],
        [_page.trailingAnchor constraintEqualToAnchor:content.trailingAnchor],
        [_page.bottomAnchor constraintEqualToAnchor:content.bottomAnchor]
    ]];
    return self;
}
- (void)dismissSignIn:(id)sender { [self.sheetParent endSheet:self]; }
- (void)webViewDidClose:(WKWebView*)view { [self dismissSignIn:nil]; }
- (void)webView:(WKWebView*)view decidePolicyForNavigationAction:(WKNavigationAction*)action
    decisionHandler:(void (^)(WKNavigationActionPolicy))decision
{
    NSURL* url = action.request.URL;
    const bool secure = [url.scheme.lowercaseString isEqualToString:@"https"] && !url.user && !url.password;
    decision (secure || [url.absoluteString isEqualToString:@"about:blank"]
                  ? WKNavigationActionPolicyAllow : WKNavigationActionPolicyCancel);
}
- (void)webView:(WKWebView*)view didCommitNavigation:(WKNavigation*)navigation
{
    address.stringValue = view.URL.host ? view.URL.host : native (I18n::tr ("library.loadingAction"));
}
- (void)webView:(WKWebView*)view requestMediaCapturePermissionForOrigin:(WKSecurityOrigin*)origin
    initiatedByFrame:(WKFrameInfo*)frame type:(WKMediaCaptureType)type decisionHandler:(void (^)(WKPermissionDecision))decision
{
    decision (WKPermissionDecisionDeny);
}
@end

@interface MWPlaylistWebsite : NSObject <WKNavigationDelegate, WKUIDelegate>
{
    MusicSourceAccount account;
    PlaylistWebsite::Selection selection;
    WebsitePlaylists::Items previous;
    PlaylistWebsite::Mode mode;
    juce::StringArray pages, visited;
    int generation, step, waiting;
    bool retried, advancing, showingPanel, replacingProfile, readingPage;
    NSPanel* sheet;
    WKWebView* browser;
    MWWebsiteLoginView* login;
    NSSize expandedSize;
    NSTextField* status;
    NSButton* add;
    NSButton* done;
    NSButton* back;
}
- (void)open:(NSWindow*)window account:(const MusicSourceAccount&)settings
  mode:(PlaylistWebsite::Mode)operation tokens:(const SkinTokenStore*)tokens dark:(bool)dark freshProfile:(bool)fresh
  completion:(std::function<void (WebsitePlaylists::Items)>)completion;
@end

@implementation MWPlaylistWebsite

- (void)open:(NSWindow*)window account:(const MusicSourceAccount&)settings
  mode:(PlaylistWebsite::Mode)operation tokens:(const SkinTokenStore*)tokens dark:(bool)dark freshProfile:(bool)fresh
  completion:(std::function<void (WebsitePlaylists::Items)>)completion
{
    account = settings;
    mode = operation;
    const auto& web = account.website;
    replacingProfile = fresh && ! web.saved.empty();
    if (web.libraryPage.isEmpty() && web.libraryLinkClass.isNotEmpty() && mode != PlaylistWebsite::Mode::browse)
    {
        mode = PlaylistWebsite::Mode::signIn;
        pages.add (web.page);
    }
    else if (web.libraryPage.isEmpty()) mode = PlaylistWebsite::Mode::browse;
    else for (const auto& page : { web.libraryPage, web.savedPage, web.likedPage, web.dailyPage })
        if (page.isNotEmpty()) pages.addIfNotAlreadyThere (page);
    auto size = window.contentView.bounds.size;
    const auto width = std::min (1120.0, size.width - 40);
    const auto height = std::min (760.0, size.height - 66);
    expandedSize = NSMakeSize (width, height);
    const bool compact = mode != PlaylistWebsite::Mode::browse &&
        (web.loginPanelClass.isNotEmpty() || (web.loginClass.isNotEmpty() && web.page != web.libraryPage));
    const auto sheetSize = compact ? NSMakeSize (std::min (width, 526.0), std::min (height, 438.0)) : expandedSize;
    sheet = [[NSPanel alloc] initWithContentRect:NSMakeRect (0, 0, sheetSize.width, sheetSize.height)
        styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
    sheet.title = native (I18n::tr ("library.myPlaylistsTitle") + settings.serviceUrl);
    auto* config = [WKWebViewConfiguration new];
    config.websiteDataStore = [WKWebsiteDataStore nonPersistentDataStore];
    if (@available (macOS 14.0, *))
        if (web.profileID.isNotEmpty())
        {
            NSUUID* identifier = [[NSUUID alloc] initWithUUIDBytes:juce::Uuid (web.profileID).getRawData()];
            config.websiteDataStore = [WKWebsiteDataStore dataStoreForIdentifier:identifier];
        }
    config.mediaTypesRequiringUserActionForPlayback = WKAudiovisualMediaTypeAll;
    config.preferences.javaScriptCanOpenWindowsAutomatically = NO;
    browser = [[WKWebView alloc] initWithFrame:NSZeroRect configuration:config];
    browser.navigationDelegate = self;
    browser.UIDelegate = self;
    if (compact) login = [[MWWebsiteLoginView alloc] initWithBrowser:browser];
    else browser.pageZoom = std::min (1.0, width / 1140.0);
    NSView* pageView = compact ? (NSView*)login : browser;
    auto* content = [[MWPlaylistWebsiteView alloc] initWithFrame:sheet.contentView.bounds page:pageView
        origin:native (settings.serviceUrl) persistent:config.websiteDataStore.isPersistent target:self];
    sheet.contentView = content;
    [content applySkin:tokens dark:dark];
    back = content.back;
    add = content.add;
    done = content.done;
    status = content.status;
    if (mode != PlaylistWebsite::Mode::browse)
    {
        add.title = native (I18n::tr ("library.browseManually"));
        add.toolTip = native (I18n::tr ("library.openTheLibraryAndSelectPagesYourself"));
        done.hidden = YES;
        status.stringValue = native (I18n::tr ("library.websiteAutoLoadPrompt"));
    }
    if (compact)
    {
        back.hidden = YES;
        content.startPage.title = web.loginPanelClass.isEmpty() ? native (I18n::tr ("library.refreshSignInCode")) : native (I18n::tr ("library.restartSignIn"));
        content.startPage.toolTip = web.loginPanelClass.isEmpty() ? native (I18n::tr ("library.requestCode"))
                                                                : native (I18n::tr ("library.restartSignInHint"));
        content.startPage.hidden = YES;
        add.title = native (I18n::tr ("library.openWebsite"));
        add.toolTip = native (I18n::tr ("library.continueSignIn"));
        status.stringValue = native (I18n::tr ("library.loadingSignIn"));
    }
    [content layoutSubtreeIfNeeded];
    [window beginSheet:sheet completionHandler:^(NSModalResponse response)
    {
        ++self->generation;
        [self->browser stopLoading];
        [self->browser removeFromSuperview];
        self->browser.navigationDelegate = nil;
        self->browser.UIDelegate = nil;
        self->browser = nil;
        self->login = nil;
        self->sheet = nil;
        completion (response == NSModalResponseOK ? std::move (self->selection.items) : WebsitePlaylists::Items {});
    }];
    if (mode == PlaylistWebsite::Mode::refresh) [self nextPage];
    else [self loadPath:web.page];
}

- (void)loadPath:(const juce::String&)path
{
    ++generation;
    NSURL* url = [NSURL URLWithString:native (account.serviceUrl + path)];
    [browser loadRequest:[NSURLRequest requestWithURL:url]];
    // Navigating a single-page app by fragment need not start a new document.
    [self checkLibrary];
}

- (void)goBack:(id)sender
{
    [self browseManually];
    [browser goBack];
}

- (void)loadLibrary:(id)sender
{
    if (login.compact)
    {
        waiting = 0;
        ((MWPlaylistWebsiteView*) sheet.contentView).startPage.hidden = YES;
        [login showCode:NSZeroRect];
        status.stringValue = native (I18n::tr ("library.loadingSignIn"));
        if ([browser.URL.absoluteString isEqualToString:native (account.serviceUrl + account.website.page)])
            [browser reload];
        else [self loadPath:account.website.page];
        return;
    }
    [self browseManually];
    [self loadPath:account.website.page];
}

- (void)expandWebsite
{
    if (!login.compact) return;
    [login showWebsite];
    back.hidden = NO;
    auto* startPage = ((MWPlaylistWebsiteView*) sheet.contentView).startPage;
    startPage.hidden = NO;
    startPage.title = native (I18n::tr ("library.startPage"));
    startPage.toolTip = native (I18n::tr ("library.returnToTheWebsiteSSignInPage"));
    browser.pageZoom = std::min (1.0, expandedSize.width / 1140.0);
    [sheet setContentSize:expandedSize];
    add.title = native (I18n::tr ("library.browseManually"));
    add.toolTip = native (I18n::tr ("library.selectPages"));
    status.stringValue = native (I18n::tr ("library.websiteAutoLoadPrompt"));
}

- (void)setReadingPage:(BOOL)pending
{
    readingPage = pending;
    done.enabled = ! pending && ! selection.items.empty();
    add.enabled = ! pending && ! browser.loading;
}

- (void)browseManually
{
    [self expandWebsite];
    ++generation;
    mode = PlaylistWebsite::Mode::browse;
    add.title = native (I18n::tr ("library.addPlaylistsFromPage"));
    add.toolTip = native (I18n::tr ("library.websiteCollectVisible"));
    done.hidden = NO;
    [self setReadingPage:NO];
    status.stringValue = native (I18n::tr ("library.websiteCollectPrompt"));
}

- (void)cancel:(id)sender { [sheet.sheetParent endSheet:sheet returnCode:NSModalResponseCancel]; }
- (void)save:(id)sender
{
    if (! sheet || sheet.attachedSheet || readingPage || selection.items.empty()) return;
    ++generation; // No outstanding inspection may change the selection under the confirmation.
    const auto review = selection.needsReview (account.website.saved);
    if (review || replacingProfile)
    {
        NSAlert* alert = [NSAlert new];
        alert.messageText = replacingProfile && ! review ? native (I18n::tr ("library.websiteReplaceProfile"))
                                                         : native (I18n::tr ("library.websiteReviewPages"));
        alert.informativeText = replacingProfile ? native (I18n::tr ("library.websiteReplaceProfileWarning"))
                                                 : native (I18n::tr ("library.websiteReplaceWarning"));
        [alert addButtonWithTitle:native (I18n::tr ("library.cancel"))];
        [alert addButtonWithTitle:native (I18n::tr ("library.save"))];
        [alert beginSheetModalForWindow:sheet completionHandler:^(NSModalResponse response)
        {
            if (response == NSAlertSecondButtonReturn)
                [self->sheet.sheetParent endSheet:self->sheet returnCode:NSModalResponseOK];
            else if (sender == nil) [self cancel:nil];
        }];
        return;
    }
    [sheet.sheetParent endSheet:sheet returnCode:NSModalResponseOK];
}

- (void)merge:(PlaylistWebsite::Page)page
{
    selection.merge (std::move (page), mode);
    done.enabled = ! selection.items.empty();
    done.title = native (I18n::format ("library.webDoneCount", {{ "count", juce::String (selection.items.size()) }}));
}

- (void)addPage:(id)sender
{
    if (! sheet || sheet.attachedSheet || readingPage) return;
    if (login.compact) { [self expandWebsite]; return; }
    if (mode != PlaylistWebsite::Mode::browse)
    {
        [self browseManually];
        if (account.website.libraryPage.isNotEmpty()) [self loadPath:account.website.libraryPage];
        return;
    }
    [self setReadingPage:YES];
    const auto ticket = ++generation;
    PlaylistWebsite::inspect (browser, account, {}, [self, ticket] (PlaylistWebsite::Page page)
    {
        if (! self->sheet || self->generation != ticket) return;
        [self setReadingPage:NO];
        if (page.entries.empty())
        {
            self->selection.partial = self->selection.partial || page.incomplete;
            self->status.stringValue = page.incomplete ? native (I18n::tr ("library.websitePartialPages"))
                                                       : native (I18n::tr ("library.websiteNoPlaylists"));
            return;
        }
        [self merge:std::move (page)];
        self->status.stringValue = self->selection.needsReview (self->account.website.saved)
            ? native (I18n::tr ("library.websiteReviewPages"))
            : native (I18n::tr ("library.addAnotherPageOrChooseDoneToSaveMessage"));
    });
}

- (void)nextPage
{
    [login showCode:NSZeroRect];
    previous.clear();
    visited.clear();
    advancing = false;
    waiting = 0;
    if (step >= pages.size())
    {
        const auto shorter = ! replacingProfile && PlaylistWebsite::needsSaveConfirmation (account.website.saved, selection.items, false);
        if (selection.items.empty() || selection.partial || shorter)
        {
            [self browseManually];
            status.stringValue = selection.items.empty() ? native (I18n::tr ("library.websiteAddPageHint"))
                : shorter ? native (I18n::tr ("library.websiteReviewPages")) : native (I18n::tr ("library.websitePartialPages"));
        }
        else [self save:nil];
        return;
    }
    if (pages[step] == account.website.dailyPage) status.stringValue = native (I18n::tr ("library.loadingDailyPicksAction"));
    else if (pages[step] == account.website.likedPage) status.stringValue = native (I18n::tr ("library.loadingLikedSongsAction"));
    else status.stringValue = native (I18n::tr ("library.loadingPlaylistsAction"));
    [self loadPath:pages[step]];
}

- (void)checkLibrary
{
    if (! sheet || sheet.attachedSheet || mode == PlaylistWebsite::Mode::browse) return;
    const auto ticket = generation;
    __weak MWPlaylistWebsite* weakSelf = self;
    dispatch_after (dispatch_time (DISPATCH_TIME_NOW, 550 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^
    {
        MWPlaylistWebsite* owner = weakSelf;
        if (! owner || ! owner->sheet || owner->sheet.attachedSheet || owner->generation != ticket || ! owner->browser) return;
        const auto target = owner->pages[owner->step];
        const auto action = owner->advancing ? PlaylistWebsite::Step::advance :
            owner->mode == PlaylistWebsite::Mode::signIn && owner->login.compact
                ? PlaylistWebsite::Step::presentLogin : PlaylistWebsite::Step::read;
        PlaylistWebsite::inspect (owner->browser, owner->account, target, [owner, ticket] (PlaylistWebsite::Page page)
        {
            if (! owner->sheet || owner->generation != ticket) return;
            [owner acceptPage:std::move (page)];
        }, action);
    });
}

- (void)acceptPage:(PlaylistWebsite::Page)page
{
    if (advancing)
    {
        advancing = false;
        if (page.advanced) { [self checkLibrary]; return; }
        selection.partial = true;
        ++step;
        [self nextPage];
        return;
    }
    if (mode == PlaylistWebsite::Mode::signIn)
    {
        auto* startPage = ((MWPlaylistWebsiteView*) sheet.contentView).startPage;
        if (login.compact && ! NSIsEmptyRect (page.signInCode))
        {
            waiting = 0;
            showingPanel = page.loginPanel;
            startPage.title = showingPanel ? native (I18n::tr ("library.restartSignIn")) : native (I18n::tr ("library.refreshSignInCode"));
            startPage.toolTip = showingPanel ? native (I18n::tr ("library.restartSignInHint")) : native (I18n::tr ("library.requestCode"));
            if (page.loginPanel)
            {
                const auto rect = NSIntegralRect (page.signInCode);
                const auto desired = NSMakeSize (std::min (expandedSize.width, std::max (526.0, NSWidth (rect) + 24)),
                                                  std::min (expandedSize.height, std::max (438.0, NSHeight (rect) + 116)));
                if (! NSEqualSizes (sheet.contentView.bounds.size, desired)) [sheet setContentSize:desired];
                [login showPanel:rect];
            }
            else [login showCode:page.signInCode];
            startPage.hidden = NO;
            status.stringValue = page.loginPanel ? native (I18n::tr ("library.signInSync"))
                                                  : native (I18n::tr ("library.scanWithApp"));
            [self checkLibrary];
            return;
        }
        if (page.libraryLink.isNotEmpty())
        {
            account.website.libraryPage = page.libraryLink;
            pages.set (0, page.libraryLink);
        }
        else if (! page.avatar && (! page.inLibrary || page.entries.empty()))
        {
            if (login.compact && ! startPage.hidden)
            {
                [login showCode:NSZeroRect];
                status.stringValue = showingPanel ? native (I18n::tr ("library.followWebsiteSignIn"))
                                                 : native (I18n::tr ("library.confirmContinue"));
                if (account.website.libraryLinkClass.isNotEmpty() && ++waiting >= 16)
                {
                    [self browseManually];
                    status.stringValue = native (I18n::tr ("library.openPlaylists"));
                    return;
                }
            }
            else if (login.compact && ++waiting >= 12)
            {
                [self expandWebsite];
                status.stringValue = native (I18n::tr ("library.websiteManualSignIn"));
            }
            [self checkLibrary];
            return;
        }
        [login showCode:NSZeroRect];
        if (login.compact) startPage.hidden = YES;
        waiting = 0;
        mode = PlaylistWebsite::Mode::refresh;
        if (! page.inLibrary)
        {
            [self nextPage];
            return;
        }
    }
    ++waiting;
    if (! page.entries.empty() && page.inLibrary)
    {
        if (page.entries == previous)
        {
            juce::MemoryOutputStream identity;
            identity.writeString (page.pageNumber);
            for (const auto& item : page.entries)
            {
                identity.writeString (item.id);
                for (const auto& track : item.tracks) identity.writeString (track);
            }
            const auto key = juce::SHA256 (identity.getMemoryBlock()).toHexString();
            if (visited.contains (key))
            {
                if (waiting < 12) { [self checkLibrary]; return; }
                selection.partial = true;
                ++step;
                [self nextPage];
                return;
            }
            visited.add (key);
            const bool hasNext = page.hasNext, incomplete = page.incomplete;
            [self merge:std::move (page)];
            if (hasNext && ! incomplete && visited.size() < 200 && selection.items.size() < 1000)
            {
                advancing = true;
                waiting = 0;
                previous.clear();
                status.stringValue = native (I18n::format ("library.loadingPage", {{ "page", juce::String (visited.size() + 1) }}));
                [self checkLibrary];
                return;
            }
            if (hasNext) selection.partial = true;
            ++step;
            [self nextPage];
            return;
        }
        previous = std::move (page.entries);
    }
    else previous.clear();

    if (waiting >= 12)
    {
        if (! page.avatar && selection.items.empty() && ! retried
            && (! page.inLibrary || account.website.loginClass.isNotEmpty()))
        {
            retried = true;
            mode = PlaylistWebsite::Mode::signIn;
            step = 0;
            waiting = 0;
            status.stringValue = native (I18n::tr ("library.signInToUpdateYourPlaylistsMessage"));
            [self loadPath:account.website.page];
            return;
        }
        if (! page.inLibrary || ! previous.empty() || ! visited.isEmpty() || page.incomplete) selection.partial = true;
        ++step;
        [self nextPage];
        return;
    }
    [self checkLibrary];
}

- (WKWebView*)webView:(WKWebView*)view createWebViewWithConfiguration:(WKWebViewConfiguration*)configuration
    forNavigationAction:(WKNavigationAction*)action windowFeatures:(WKWindowFeatures*)features
{
    if (!sheet || sheet.attachedSheet || mode != PlaylistWebsite::Mode::signIn || !action.sourceFrame.mainFrame
        || !login.compact || account.website.loginPanelClass.isEmpty()) return nil;
    ++generation;
    auto* panel = [[MWWebsiteSignInWindow alloc] initWithConfiguration:configuration owner:sheet.sheetParent];
    [sheet beginSheet:panel completionHandler:^(NSModalResponse)
    {
        [panel.page stopLoading];
        self->waiting = 0;
        ++self->generation;
        [self checkLibrary];
    }];
    return panel.page;
}

- (void)webView:(WKWebView*)view decidePolicyForNavigationAction:(WKNavigationAction*)action
    decisionHandler:(void (^)(WKNavigationActionPolicy))decision
{
    NSURL* url = action.request.URL;
    const bool secure = [url.scheme.lowercaseString isEqualToString:@"https"] && ! url.user && ! url.password;
    const bool frame = action.targetFrame && ! action.targetFrame.mainFrame;
    if (frame)
    {
        decision (secure || [url.scheme isEqualToString:@"about"] || [url.scheme isEqualToString:@"data"]
                      ? WKNavigationActionPolicyAllow : WKNavigationActionPolicyCancel);
        return;
    }
    const bool trusted = secure && SourceHttp::sameOrigin (juce::URL::createWithoutParsing (account.serviceUrl),
        juce::URL::createWithoutParsing (juce::String::fromUTF8 (url.absoluteString.UTF8String).upToFirstOccurrenceOf ("#", false, false)));
    if (!action.targetFrame && action.sourceFrame.mainFrame && mode == PlaylistWebsite::Mode::signIn
        && login.compact && account.website.loginPanelClass.isNotEmpty()
        && (secure || [url.absoluteString isEqualToString:@"about:blank"]))
    {
        decision (WKNavigationActionPolicyAllow);
        return;
    }
    if (! trusted)
    {
        decision (WKNavigationActionPolicyCancel);
        status.stringValue = native (I18n::tr ("library.stayOnTheMusicWebsiteAndUseItsMessage"));
        return;
    }
    if (! action.targetFrame)
    {
        decision (WKNavigationActionPolicyCancel);
        [view loadRequest:action.request];
        return;
    }
    decision (WKNavigationActionPolicyAllow);
}

- (void)webView:(WKWebView*)view didStartProvisionalNavigation:(WKNavigation*)navigation
{
    ++generation;
    advancing = false;
    [self setReadingPage:NO];
    add.enabled = NO;
}
- (void)webView:(WKWebView*)view didFinishNavigation:(WKNavigation*)navigation
{
    ++generation;
    [self setReadingPage:NO];
    add.enabled = YES;
    back.enabled = view.canGoBack;
    [self checkLibrary];
}
- (void)webView:(WKWebView*)view didFailProvisionalNavigation:(WKNavigation*)navigation withError:(NSError*)error
{
    if (error.code == NSURLErrorCancelled)
    {
        if (! view.loading && ! readingPage) add.enabled = YES;
        return;
    }
    [self browseManually];
    add.enabled = YES;
    status.stringValue = native (I18n::tr ("library.websiteLoadFailure"));
    back.enabled = view.canGoBack;
}
- (void)webView:(WKWebView*)view didFailNavigation:(WKNavigation*)navigation withError:(NSError*)error
{
    [self webView:view didFailProvisionalNavigation:navigation withError:error];
}
- (void)webView:(WKWebView*)view requestMediaCapturePermissionForOrigin:(WKSecurityOrigin*)origin
    initiatedByFrame:(WKFrameInfo*)frame type:(WKMediaCaptureType)type decisionHandler:(void (^)(WKPermissionDecision))decision
{
    decision (WKPermissionDecisionDeny);
}
@end

namespace
{
NSColor* nativeColour (juce::Colour colour)
{
    return [NSColor colorWithSRGBRed:colour.getFloatRed() green:colour.getFloatGreen()
                                blue:colour.getFloatBlue() alpha:1.0];
}

NSFont* websiteFont (const SkinFontValue* font, CGFloat size)
{
    // Login instructions and buttons share the system typeface with the site origin.
    const NSFontWeight weights[] { NSFontWeightRegular, NSFontWeightMedium, NSFontWeightSemibold, NSFontWeightBold };
    const auto weight = font ? std::clamp (font->weight, 400, 700) : 400;
    return [NSFont systemFontOfSize:size weight:weights[(weight - 400) / 100]];
}
}

@implementation MWPlaylistWebsiteView
{
    NSStackView* toolbar;
    NSStackView* footer;
    NSTextField* address;
    NSTextField* privacy;
    NSButton* library;
    NSButton* cancel;
    NSLayoutConstraint* toolbarHeight;
    NSLayoutConstraint* footerHeight;
}

- (NSButton*)startPage { return library; }

- (instancetype)initWithFrame:(NSRect)frame page:(NSView*)page origin:(NSString*)origin
                   persistent:(BOOL)persistent target:(id)target
{
    self = [super initWithFrame:frame];
    if (! self) return nil;
    _back = [NSButton buttonWithTitle:native (I18n::tr ("library.back")) target:target action:@selector(goBack:)];
    _back.enabled = NO;
    _back.toolTip = native (I18n::tr ("library.back"));
    library = [NSButton buttonWithTitle:native (I18n::tr ("library.startPage")) target:target action:@selector(loadLibrary:)];
    library.toolTip = native (I18n::tr ("library.returnToTheWebsiteSSignInPage"));
    address = [NSTextField labelWithString:origin];
    address.toolTip = origin;
    address.alignment = NSTextAlignmentCenter;
    address.lineBreakMode = NSLineBreakByTruncatingMiddle;
    [address setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    privacy = [NSTextField labelWithString:persistent ? native (I18n::tr ("library.rememberedOnThisMac")) : native (I18n::tr ("library.temporarySession"))];
    privacy.toolTip = persistent ? native (I18n::tr ("library.useSignOutToRemoveThisAccountSMessage"))
                                 : native (I18n::tr ("library.websiteTemporarySessionHint"));
    toolbar = [NSStackView stackViewWithViews:@[_back, library]];
    [toolbar addView:address inGravity:NSStackViewGravityCenter];
    [toolbar addView:privacy inGravity:NSStackViewGravityTrailing];

    _status = [NSTextField wrappingLabelWithString:native (I18n::tr ("library.afterSigningInOpenMyMusicOnTheMessage"))];
    _status.maximumNumberOfLines = 2;
    _status.lineBreakMode = NSLineBreakByWordWrapping;
    [_status setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    [_status setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    cancel = [NSButton buttonWithTitle:native (I18n::tr ("library.cancel")) target:target action:@selector(cancel:)];
    cancel.keyEquivalent = @"\033";
    _add = [NSButton buttonWithTitle:native (I18n::tr ("library.addPlaylistsFromPage")) target:target action:@selector(addPage:)];
    _add.toolTip = native (I18n::tr ("library.collectPageHint"));
    _add.enabled = NO;
    _done = [NSButton buttonWithTitle:native (I18n::tr ("library.done")) target:target action:@selector(save:)];
    _done.enabled = NO;
    footer = [NSStackView stackViewWithViews:@[_status, cancel, _add, _done]];
    footer.distribution = NSStackViewDistributionFill;
    toolbar.wantsLayer = YES;
    footer.wantsLayer = YES;
    for (NSView* item in @[toolbar, page, footer])
    {
        item.translatesAutoresizingMaskIntoConstraints = NO;
        [self addSubview:item];
    }
    toolbarHeight = [toolbar.heightAnchor constraintEqualToConstant:42];
    footerHeight = [footer.heightAnchor constraintEqualToConstant:58];
    [NSLayoutConstraint activateConstraints:@[
        toolbarHeight, footerHeight,
        [toolbar.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
        [toolbar.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
        [toolbar.topAnchor constraintEqualToAnchor:self.topAnchor],
        [footer.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
        [footer.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
        [footer.bottomAnchor constraintEqualToAnchor:self.bottomAnchor],
        [page.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
        [page.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
        [page.topAnchor constraintEqualToAnchor:toolbar.bottomAnchor],
        [page.bottomAnchor constraintEqualToAnchor:footer.topAnchor]
    ]];
    return self;
}

- (void)applySkin:(const SkinTokenStore*)tokens dark:(bool)dark
{
    const auto metric = [tokens] (const char* key, double fallback, double low, double high)
    {
        const auto* value = tokens ? tokens->find<double> (key) : nullptr;
        return value ? std::clamp (*value, low, high) : fallback;
    };
    const auto colour = [tokens, dark] (const char* name) -> const juce::Colour*
    {
        if (! tokens) return nullptr;
        const juce::String prefix = dark ? "colors.website.dark." : "colors.website.light.";
        if (const auto* value = tokens->find<juce::Colour> (prefix + name)) return value;
        return tokens->find<juce::Colour> ("colors.website." + juce::String (name));
    };
    const auto padding = metric ("metrics.website.padding", 14, 8, 32);
    const auto gap = metric ("metrics.website.gap", 8, 4, 20);
    auto* appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
    for (NSStackView* row in @[toolbar, footer])
    {
        row.appearance = appearance;
        row.edgeInsets = NSEdgeInsetsMake (0, padding, 0, padding);
        row.spacing = gap;
    }
    const auto* top = colour ("toolbar");
    const auto* bottom = colour ("footer");
    __block NSColor* fill;
    [appearance performAsCurrentDrawingAppearance:^{
        fill = [NSColor.windowBackgroundColor colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    }];
    const auto windowBackground = fill
        ? juce::Colour::fromFloatRGBA (static_cast<float> (fill.redComponent), static_cast<float> (fill.greenComponent),
                                      static_cast<float> (fill.blueComponent), 1.0f)
        : (dark ? juce::Colours::black : juce::Colours::white);
    toolbar.layer.backgroundColor = nativeColour (top ? *top : windowBackground).CGColor;
    footer.layer.backgroundColor = nativeColour (bottom ? *bottom : windowBackground).CGColor;
    const auto textColour = [&] (const char* key, const juce::Colour* background, NSColor* fallback)
    {
        const auto* value = colour (key);
        if (! value && ! background) return fallback;
        const auto surface = background ? background->withAlpha (1.0f) : windowBackground;
        return nativeColour (SkinSession::readableTextColour (value ? *value : surface.contrasting(), surface));
    };
    address.textColor = textColour ("origin", top, NSColor.labelColor);
    privacy.textColor = textColour ("privacy", top, NSColor.secondaryLabelColor);
    _status.textColor = textColour ("status", bottom, NSColor.secondaryLabelColor);

    const auto textSize = metric ("metrics.website.textSize", NSFont.smallSystemFontSize, 11, 15);
    address.font = [NSFont systemFontOfSize:std::max (13.0, textSize) weight:NSFontWeightMedium];
    privacy.font = [NSFont systemFontOfSize:textSize];
    _status.font = websiteFont (tokens ? tokens->find<SkinFontValue> ("fonts.website.status") : nullptr, textSize);
    const auto buttonSize = metric ("metrics.website.buttonSize", NSFont.systemFontSize, 12, 15);
    auto* buttonFont = websiteFont (tokens ? tokens->find<SkinFontValue> ("fonts.website.button") : nullptr, buttonSize);
    const auto* button = colour ("button");
    const auto* primary = colour ("primary");
    for (NSButton* action in @[_back, library, cancel, _add, _done])
    {
        action.font = buttonFont;
        action.bezelColor = button ? nativeColour (*button) : nil;
    }
    _done.bezelColor = primary ? nativeColour (*primary) : NSColor.controlAccentColor;
    toolbarHeight.constant = metric ("metrics.website.toolbarHeight", 42, 38, 72);
    footerHeight.constant = metric ("metrics.website.footerHeight", 58, 48, 96);
}
@end

void PlaylistWebsite::open (NSWindow* window, const MusicSourceAccount& account,
                            std::function<void (WebsitePlaylists::Items)> completion, Mode mode,
                            const SkinTokenStore* tokens, bool dark, bool freshProfile)
{
    auto* picker = [MWPlaylistWebsite new];
    [picker open:window account:account mode:mode tokens:tokens dark:dark freshProfile:freshProfile completion:std::move (completion)];
}

void PlaylistWebsite::refreshSkin (const juce::Component& host, const SkinTokenStore* tokens, bool dark)
{
    if (auto* peer = host.getPeer())
    {
        auto* view = [(__bridge NSView*) peer->getNativeHandle() window].attachedSheet.contentView;
        if ([view isKindOfClass:MWPlaylistWebsiteView.class])
            [(MWPlaylistWebsiteView*)view applySkin:tokens dark:dark];
    }
}

void OnlineMusicPanel::openPlaylistWebsite (bool switchAccount, bool manual)
{
    auto* peer = getPeer();
    auto* window = peer ? [(__bridge NSView*) peer->getNativeHandle() window] : nil;
    if (! window || window.attachedSheet) return;
    const auto* source = OnlineMusicCatalog::selected (sources.view().configuration, providerId, false);
    if (! source || source->id != sourceId || ! personalCollections || ! websiteMode) return;
    auto account = source->providers.at (providerId).account;
    if (! account.usesWebsite() || ! account.isValid()) return;
    const auto oldID = account.website.profileID;
    const bool fresh = switchAccount || oldID.isEmpty();
    if (fresh) account.website.profileID = juce::Uuid().toString();
    const auto mode = manual ? PlaylistWebsite::Mode::browse : fresh ? PlaylistWebsite::Mode::signIn : PlaylistWebsite::Mode::refresh;
    PlaylistWebsite::open (window, account,
        [safe = juce::Component::SafePointer<OnlineMusicPanel> (this), id = sourceId, key = providerId, digest = source->digest,
         profile = account.website.profileID, oldID, fresh] (WebsitePlaylists::Items entries)
        {
            if (! entries.empty() && safe && safe->sourceId == id && safe->providerId == key && safe->personalCollections)
            {
                const auto* current = OnlineMusicCatalog::selected (safe->sources.view().configuration, key, false);
                if (current && current->id == id && current->digest == digest && current->providers.at (key).account.website.profileID == oldID)
                {
                    const auto count = static_cast<int> (entries.size());
                    auto result = safe->sources.saveWebsitePlaylists (id, key, digest, std::move (entries), profile);
                    safe->refresh();
                    if (result.wasOk())
                    {
                        if (safe && safe->onNotice)
                            safe->onNotice (I18n::format (count == 1 ? "library.syncedOne" : "library.syncedMany",
                                                         {{ "count", juce::String (count) }}));
                        return;
                    }
                }
            }
            if (fresh) WebsiteSession::remove (profile, [] (juce::Result result)
            {
                if (result.failed()) juce::Logger::writeToLog (result.getErrorMessage());
            });
        }, mode, adapter.tokensFor (*this, SkinRenderTarget::onlineCatalog), controller.isDarkAppearance(), fresh);
}
