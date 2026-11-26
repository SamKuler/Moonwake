moonwake.register({
    name: 'Field notes', version: '1',
    providers: [{id: 'performances', name: 'Recordings', actions: ['search','details','playlist','resolve','lyrics','artwork'], qualities:['original']}]
}, async ({action, params}) => {
    const track = id => ({
        id, title: 'Field ' + id, artists: ['Band'], album: 'Takes', durationSeconds: 16,
        publicMusicInfo: {songmid: id, songid: 11, text: '0011'}
    })
    if (action === 'resolve') {
        if (params.quality !== 'original') throw Error('Wrong quality')
        return {url:'AUDIO_URL', version:'one'}
    }
    if (action === 'lyrics') return {lyric:'[00:00.00]Source lyric'}
    if (action === 'artwork') return {url:'ART_URL'}
    if (action === 'details') return {items: params.ids.map(track)}
    if (action === 'playlist') {
        if (!['share/field','field'].includes(params.input)) throw Error('Unknown playlist')
        return { id:'field', name:'Live set', items:params.cursor ? [track('02')] : [track('01'),track('01')],
            nextCursor: params.cursor ? null : 'last' }
    }
    if (params.query === 'pending') return new Promise(() => {})
    return {items:[track(params.cursor ? '02' : '01')], nextCursor:params.cursor ? null : 'last'}
})
