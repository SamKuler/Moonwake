// Source API 1.1. Replace the example service and its field names with your
// provider's documented values. The public catalogue works offline.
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
        const route = action === 'collections' ? '/me/sets' : '/sets/' + encodeURIComponent(input) + '/songs'
        return route + '?size=' + limit + (cursor ? '&after=' + encodeURIComponent(cursor) : '')
    },
    map({ action, data }) {
        const nextCursor = data.after || null
        if (action === 'collections') {
            const items = data.sets.map(set => ({
                id: set.key, name: set.title, kind: 'playlist', category: set.group
            }))
            return { items, nextCursor }
        }
        const items = data.songs.map(song => ({
            id: song.key, title: song.title, artists: [song.artist],
            album: song.album, durationSeconds: song.ms / 1000
        }))
        return { id: data.key, name: data.title, items, nextCursor }
    }
}

moonwake.register({
    name: 'Harbour',
    providers: [{
        id: 'harbour', name: 'Harbour', actions: ['collections', 'playlist'],
        account: { serviceUrl: 'https://music.example/api', scope: 'library.read', adapter }
    }]
}, async ({ action }) => action === 'collections'
    ? { items: [{ kind: 'playlist', id: 'dawn', name: 'Dawn' }], nextCursor: null }
    : { id: 'dawn', name: 'Dawn', nextCursor: null, items: [
        { id: 't1', title: 'Tide', artists: ['Isla'], album: 'Harbour', durationSeconds: 192 }
    ] })
