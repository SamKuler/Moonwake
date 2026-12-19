// Moonwake Source API 1. Offline example. Search for "Daybreak" in Online.
const song = {
    id: 'daybreak-01',
    title: 'Daybreak',
    artists: ['Example Ensemble'],
    album: 'First Light',
    durationSeconds: 120
}

const catalogue = [
    song,
    { ...song, id: 'dusk-02', title: 'Dusk', durationSeconds: 159 },
    { ...song, id: 'tide-03', title: 'High Tide', durationSeconds: 192 }
]
const lists = [
    { id: 'today', kind: 'playlist', category: 'Discover', name: 'Daily picks' },
    { id: 'coast', kind: 'playlist', category: 'Playlists', name: 'By the coast' }
]

moonwake.register({
    name: 'Daybreak',
    author: 'Moonwake',
    version: '1.0.0',
    description: 'Offline playlists, daily picks, search and timed lyrics. No audio playback.',
    providers: [{ id: 'example.daybreak', name: 'Daybreak', actions: ['collections', 'playlist', 'search', 'lyrics'] }]
}, async ({ action, params }) => {
    if (action === 'collections') return { items: lists, nextCursor: null }
    if (action === 'playlist') {
        const list = lists.find(item => item.id === params.input)
        if (!list) throw new Error('Unknown playlist')
        // A real provider can return its authorised recommendations here.
        const now = new Date()
        const day = Date.UTC(now.getFullYear(), now.getMonth(), now.getDate()) / 86400000
        const items = list.id === 'today'
            ? [catalogue[day % catalogue.length], catalogue[(day + 1) % catalogue.length]]
            : catalogue
        return { id: list.id, name: list.name, items, nextCursor: null }
    }
    if (action === 'search') {
        const query = params.query.trim().toLowerCase()
        const items = catalogue.filter(track =>
            [track.title, ...track.artists, track.album].join(' ').toLowerCase().includes(query))
        return { items, nextCursor: null }
    }

    if (action === 'lyrics' && params.id === song.id) {
        return {
            lyric: '[00:01.00]Day breaks over the bay\n[00:05.00]One sail turns to gold',
            tlyric: '[00:01.00]海湾迎来晨光\n[00:05.00]一叶帆染成金色',
            lxlyric: '[00:01.00]<00:01.00>Day <00:01.50>breaks <00:02.00>over the bay<00:04.00>\n' +
                     '[00:05.00]<00:05.00>One sail <00:06.00>turns to gold<00:08.00>'
        }
    }
    throw new Error('Unknown action or track')
})
