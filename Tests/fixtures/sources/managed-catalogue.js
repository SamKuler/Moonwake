moonwake.register({
    name: 'Field notes', version: '1',
    providers: [{id: 'performances', name: 'Recordings', actions: ['search','details','playlist','resolve','lyrics','artwork'], qualities:['original']},
        {id:'recordings', name:'Album only', actions:['playlist','resolve'], qualities:['original']}]
}, async ({provider, action, params}) => {
    const track = id => ({
        id, title: 'Field ' + id, artists: ['Band'], album: 'Takes', durationSeconds: 16,
        publicMusicInfo: {songmid: id, songid: 11, text: '0011'}
    })
    if (action === 'resolve') {
        if (provider === 'recordings' && (params.publicMusicInfo?.songmid !== params.id || params.publicMusicInfo?.text !== '0011'
            || params.publicMusicInfo?.songid !== 11)) throw Error('Missing typed album metadata')
        if (params.quality !== 'original') throw Error('Wrong quality')
        return {url:'AUDIO_URL', version:'one'}
    }
    if (action === 'search' && params.query.startsWith('http://127.0.0.1:') || action === 'lyrics' && params.id === 'slow')
        await new Promise((resolve, reject) => moonwake.request(action === 'search' ? params.query : 'LYRIC_URL', {},
            (error, response) => error ? reject(error) : resolve(response)))
    if (action === 'lyrics') return {lyric:'[00:00.00]Source lyric',tlyric:'[00:00.000]来源歌词',rlyric:'[00:00]yuan lai ge ci',lxlyric:null}
    if (action === 'artwork') return params.id === 'no-cover' ? {} : {url:'ART_URL'}
    if (action === 'details') return {items: params.ids.map(track)}
    if (action === 'playlist') {
        if (!['share/field','field'].includes(params.input)) throw Error('Unknown playlist')
        return { id:'field', name:'Live set', items:params.cursor ? [track('02')] : [track('01'),track('01')],
            nextCursor: params.cursor ? null : 'last' }
    }
    if (params.query === 'pending') return new Promise(() => {})
    return {items:[track(params.cursor ? '02' : '01')], nextCursor:params.cursor ? null : 'last'}
})
