/*!
 * @name Archive recordings
 * @description Grouped logging and metadata fixture
 * @version 1.0.0
 * @author Moonwake Tests
 */
const { EVENT_NAMES, on, send, request, currentScriptInfo } = lx
if (currentScriptInfo.name !== 'Archive recordings' || currentScriptInfo.version !== '1.0.0')
    throw Error('Script metadata was not preserved')
on(EVENT_NAMES.request, ({source, action, info}) => new Promise((resolve, reject) => {
    console.group('Playback request')
    console.groupCollapsed('Selected recording')
    console.log(source, action, info.type)
    console.table(info.musicInfo)
    console.groupEnd()
    console.time('request')
    request(info.musicInfo.endpoint + '/' + source + '/' + info.musicInfo.songmid + '/' + info.type,
        {method:'GET'}, (error, response) => {
            console.timeLog('request')
            console.timeEnd('request')
            console.groupEnd()
            if (error) reject(error)
            else resolve(response.body.url)
        })
}))
send(EVENT_NAMES.inited, {sources:{
    performances:{type:'music', name:'Archive', actions:['musicUrl'], qualitys:['320k']}
}})
