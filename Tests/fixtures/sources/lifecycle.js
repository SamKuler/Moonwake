const manifest = { name:'Lifecycle fixture', providers:[{ id:'fixture', name:'Lifecycle', actions:['details'] }] }
moonwake.register(manifest, async ({ params }) => {
    switch (params.mode) {
        case 'pending': return new Promise(() => {})
        case 'busy': for (;;) {}
        case 'memory': {
            const pages = []
            for (let i=0; i<66; i++) pages.push(new Uint8Array(4*1024*1024).fill(i + 1))
            globalThis.retainedPages = pages
            return new Promise(() => {})
        }
        case 'wide': return Object.fromEntries(Array.from({length:513}, (_, i) => ['field' + i, i]))
        case 'large': return { text:'a'.repeat(8*1024*1024) }
        case 'deep': { let value={}; for (let i=0; i<68; ++i) value={ value }; return value }
        default: return { ready:true }
    }
})
