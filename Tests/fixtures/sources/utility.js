const { buffer, crypto, zlib } = moonwake.utils
moonwake.register({ name:'Utility bench', providers:[{ id:'fixture', name:'Measurements', actions:['details'] }] },
    async ({ params }) => {
        if (params.mode === 'rsa') return { encrypted:buffer.bufToString(crypto.rsaEncrypt(buffer.from('recording'), params.pem), 'base64') }
        if (params.mode === 'inflate') return { length:(await zlib.inflate(buffer.from(params.encoded, 'base64'))).length }
        const key = '0123456789abcdef'
        const store = new Uint8Array([98,0,0,97])
        const slice = buffer.from(store.buffer, 1, 2)
        slice[0] = 98
        slice[1] = 99
        const copy = buffer.from(slice)
        slice[0] = 97
        const packed = await zlib.deflate(slice)
        return {
            view:buffer.bufToString(slice, 'hex'), copy:buffer.bufToString(copy, 'base64'),
            roundTrip:buffer.bufToString(await zlib.inflate(packed)),
            digest:crypto.md5('abc'),
            ecb:buffer.bufToString(crypto.aesEncrypt(buffer.from('abc'), 'aes-128-ecb', key, null), 'hex'),
            cbc:buffer.bufToString(crypto.aesEncrypt(buffer.from('abc'), 'aes-128-cbc', key, key), 'hex'),
            random:crypto.randomBytes(23).length,
            pure:typeof process === 'undefined' && typeof require === 'undefined' && typeof ObjC === 'undefined'
        }
    })
