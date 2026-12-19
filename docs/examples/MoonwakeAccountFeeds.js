// Moonwake Source API 1.3.0
// Replace the example service, routes and field names with those published
// by your provider. Moonwake handles the QR code and keeps the grant locally.
const adapter = {
    authorization: {
        start: {
            path: '/link/new', json: { permission: 'library.read' },
            fields: {
                device_code: 'link.ticket', verification_uri_complete: 'link.scan',
                expires_in: 'link.seconds', interval: 'link.pollEvery'
            }
        },
        poll: {
            path: '/link/check', json: {}, secretField: 'ticket',
            fields: {
                status: 'phase', access_token: 'grant.access',
                refresh_token: 'grant.renew', expires_in: 'grant.seconds'
            },
            states: {
                waiting: 'authorization_pending', seen: 'scanned', ready: 'approved',
                declined: 'access_denied', timeout: 'expired_token'
            }
        },
        refresh: {
            path: '/link/renew', secretField: 'renew',
            fields: { access_token: 'grant.access', refresh_token: 'grant.renew' }
        }
    },
    request({ action, input, cursor, limit }) {
        if (action === 'account') return '/me/profile'
        const routes = {
            playlists: '/me/sets',
            liked: '/me/favourites',
            daily: '/me/today',
            recommendations: '/me/for-you'
        }
        const path = action === 'playlist' ? '/sets/' + encodeURIComponent(input) + '/songs' : routes[action]
        if (!path) throw Error('Unsupported account action')
        return path + '?size=' + limit + (cursor ? '&after=' + encodeURIComponent(cursor) : '')
    },
    map({ action, data }) {
        if (action === 'account') return { id: data.user.key, name: data.user.nickname }
        const nextCursor = data.after || null
        if (action === 'playlists') {
            const items = data.sets.map(set => ({
                id: set.key, name: set.title, kind: 'playlist', category: set.group
            }))
            return { items, nextCursor, total: data.count }
        }
        const items = data.songs.map(song => ({
            id: song.key, title: song.title, artists: [song.artist],
            album: song.album, durationSeconds: song.ms / 1000
        }))
        // Moonwake provides the display name and stable ID for each feed.
        if (action === 'playlist') return { id: data.key, name: data.title, items, nextCursor }
        return { items, nextCursor }
    }
}

moonwake.register({
    name: 'Harbour Feeds',
    providers: [{
        id: 'harbour-feeds', name: 'Harbour Feeds', actions: ['collections', 'playlist'],
        account: {
            serviceUrl: 'https://music.example/api', scope: 'library.read',
            capabilities: ['login', 'account', 'playlists', 'liked', 'daily', 'recommendations', 'logout'],
            adapter
        }
    }]
}, async ({ action }) => action === 'collections'
    ? { items: [{ kind: 'playlist', id: 'dawn', name: 'Dawn' }], nextCursor: null }
    : { id: 'dawn', name: 'Dawn', nextCursor: null, items: [
        { id: 't1', title: 'Tide', artists: ['Isla'], album: 'Harbour', durationSeconds: 192 }
    ] })
