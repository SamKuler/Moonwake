/** @name Timer fixture */
const cancelledInit = setTimeout(() => { throw Error('Cancelled initialization timer ran') }, 0)
clearTimeout(String(cancelledInit))
let evaluating = true
setTimeout(() => {
    if (evaluating) throw Error('Initialization timer ran synchronously')
    moonwake.register({
        name:'Timer fixture',
        providers:[{ id:'fixture', name:'Fixture', actions:['details'] }]
    }, ({ params }) => new Promise((resolve, reject) => {
        if (params.mode === 'error') {
            setTimeout(() => { throw Error('Timer callback failed') }, 0)
            return
        }
        if (params.mode === 'wait') {
            setTimeout(resolve, 60000, { finished:true })
            return
        }
        if (params.mode === 'overdue') {
            const order = []
            setTimeout(() => { order.push('later'); resolve({ order }) }, 5)
            setTimeout(() => order.push('earlier'), 0)
            const until = Date.now() + 10
            while (Date.now() < until) {}
            return
        }
        if (params.mode === 'http') {
            let active = true, ticks = 0
            const tick = () => { ++ticks; if (active) setTimeout(tick, 0) }
            setTimeout(tick, 0)
            moonwake.request(params.url, {}, (error, response) => {
                active = false
                if (error) reject(error)
                else resolve({ ticks, status:response.statusCode })
            })
            return
        }
        const order = []
        let scheduling = true, cancelledPeer
        setTimeout((first, second) => {
            if (scheduling) throw Error('Request timer ran synchronously')
            order.push(first + second)
            clearTimeout(cancelledPeer)
            setTimeout(() => resolve({ order }), 0)
        }, 0, 'outer', '-argument')
        cancelledPeer = setTimeout(() => { throw Error('Cancelled ready timer ran') }, 0)
        setTimeout(() => order.push('peer'), 0)
        scheduling = false
    }))
}, 5)
evaluating = false
