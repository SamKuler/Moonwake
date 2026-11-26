/**
 * @name Field recordings
 * @description Authored protocol fixture
 */
const { EVENT_NAMES, currentScriptInfo } = lx
if (lx.version !== '2.0.0' || lx.env !== 'desktop' || !currentScriptInfo.rawScript.includes('recordings'))
    throw Error('Script information unavailable')
lx.on(EVENT_NAMES.request, async ({ source, action, info }) => {
    if (source === 'local') {
        if (action === 'lyric') return { lyric: info.musicInfo.title, rlyric: 'a' }
        if (action === 'pic') return 'https://example.test/photo'
        if (info.type !== null) throw Error('Expected null quality')
    } else if (info.type !== '320k') throw Error('Unexpected quality')
    if (source === 'performances' && (info.musicInfo.songid !== 11 || info.musicInfo.songmid !== '00Mir'))
        throw Error('Unexpected song identifier')
    return 'https://example.test/' + (info.musicInfo.songmid || info.musicInfo.id)
})
Promise.resolve().then(() => {
    lx.send(EVENT_NAMES.updateAlert, { log: 'Updated recording notes' })
    lx.send(EVENT_NAMES.inited, { sources: {
        performances: { type:'music', name:'MID recordings', actions:['musicUrl'], qualitys:['320k'] },
        sessions: { type:'music', actions:['musicUrl'], qualitys:['320k'] },
        local: { type:'music', actions:['lyric','pic','musicUrl'], qualitys:[] }
    } })
})
