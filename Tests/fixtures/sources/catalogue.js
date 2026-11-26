moonwake.register({
    name: 'Evening Recordings', author: 'Moonwake fixtures', version: '1.0',
    providers: [{ id: 'evening', name: 'Evening sessions',
        actions: ['search', 'playlist', 'details', 'lyrics', 'artwork', 'resolve'], qualities: ['wav'] }]
}, async ({ action, params }) => {
    if (action === 'resolve' && params.id === 'private') return { url:'file:///private/test' }
    if (action === 'resolve') return { url: 'https://example.test/' + params.id,
        headers: { 'X-Session': 'fixture' }, version: 'take-2', sizeBytes: 2048, mimeType: 'audio/wav' }
    if (action === 'lyrics') return { lyric: 'Under the trees' }
    if (action === 'artwork') return { url: 'https://example.test/cover' }
    if (params.query === 'reject') throw Error('Recording unavailable')
    const item = id => ({ id, title:'Evening ' + id, artists:['Field unit'], album:'Live', durationSeconds:60 })
    if (action === 'details') return { items:params.ids.map(item) }
    if (action === 'playlist') return { id:params.input, name:'Two takes', items:[item('07'),item('07')], nextCursor:null }
    if (params.query !== 'session' || params.limit !== 1) throw Error('Unexpected search request')
    return { items:[item(params.cursor || '07')], nextCursor:params.cursor ? null : '08' }
})
