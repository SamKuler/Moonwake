moonwake.register({ name:'Network fixtures', providers:[{ id:'fixture', name:'Transport', actions:['details'] }] },
    async ({ params }) => new Promise((resolve,reject) => {
        if (params.limit) {
            const active = []
            try {
                for (let i=0; i<5; ++i) active.push(moonwake.request(params.url, {}, () => {}))
                reject(Error('Expected request capacity error'))
            } catch (e) { resolve({ active:active.length, error:e.message }) }
            finally { for (const cancel of active) cancel() }
            return
        }
        let callbackCount = 0
        const request = params.requestApi === 'lx' ? lx.request : moonwake.request
        const cancel = request(params.url, params.options || {}, (err, resp, value) => {
            ++callbackCount
            if (params.throwInCallback) throw Error('Callback fixture failed')
            if (params.rethrowTransport && err) throw err
            if (err) return resolve({ error:err.message, callbackCount })
            if (value !== resp.body) return reject(Error('Body mismatch'))
            resolve({ value:value instanceof Uint8Array ? moonwake.utils.buffer.bufToString(value, 'hex') : value,
                status:resp.statusCode, callbackCount })
        })
        if (params.cancel) { cancel(); cancel() }
    }))
