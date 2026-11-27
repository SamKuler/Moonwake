/** @name Declared LX capabilities */
const sources = globalThis.fixtureSources || {
    git:{ type:'music', actions:['musicUrl','lyric','pic'], qualitys:['hires','atmos'] },
    performances:{ type:'music', actions:['musicUrl'], qualitys:['studio.master-24_96~'] },
    sessions:{ type:'music', actions:['musicUrl','lyric','pic'], qualitys:['hires'] }
}
lx.on(lx.EVENT_NAMES.request, async ({ source, action, info }) => {
    if (!Object.hasOwn(sources, source)) throw Error('Incorrect original LX source key')
    if (action === 'musicUrl') {
        if (!sources[source].qualitys.includes(info.type)) throw Error('Incorrect declared quality')
        return 'https://example.test/' + source + '/' + info.type + '/' + info.musicInfo.id
    }
    if (action === 'lyric') return { lyric:'[00:00.00]' + source + ': ' + info.musicInfo.title }
    if (action === 'pic') return 'https://example.test/' + source + '/cover'
    throw Error('Unexpected declared LX action')
})
lx.send(lx.EVENT_NAMES.inited, { sources })
