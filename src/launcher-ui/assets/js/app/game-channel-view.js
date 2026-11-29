// Settings > Updates: one row per game runtime channel (docs/game-channel.md). Check for updates also
// asks each game's channel; a newer runtime set is downloaded on request, and Update engine and server
// then switches to it.
(function () {
    'use strict';

    const POLL_MS = 400;
    const $ = id => document.getElementById(id);
    const t = (key, values) => window.LauncherI18n ? window.LauncherI18n.t(key, values) : key;
    const run = (command, data) => window.executeCommand(command, data);
    const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
    const state = { games: [], channels: {}, following: false, launcher: '' };

    function make(tag, classes, text) {
        const element = document.createElement(tag);
        if (classes) element.className = classes;
        if (text !== undefined) element.textContent = text;
        return element;
    }

    function size(bytes) {
        const mb = (bytes || 0) / (1024 * 1024);
        return mb >= 1 ? t('gameChannel.mb', { size: mb.toFixed(mb >= 100 ? 0 : 1) }) : t('gameChannel.kb', { size: Math.max(1, Math.round((bytes || 0) / 1024)) });
    }

    function line(game, info) {
        const installed = info.installed || '';
        switch (info.phase) {
            case 'checking': return t('gameChannel.checking');
            case 'up-to-date': return t('gameChannel.upToDate', { version: installed || info.bundled || info.latest });
            case 'available': return t('gameChannel.available', { version: info.latest, size: size(info.missing) });
            case 'downloading': {
                const percent = info.total ? Math.floor(100 * info.done / info.total) : 0;
                return t('gameChannel.downloading', { version: info.latest, percent });
            }
            case 'ready': return t('gameChannel.ready', { version: info.latest || info.bundled });
            case 'unpublished': return t('gameChannel.unpublished');
            case 'offline': return t('gameChannel.offline');
            case 'error': return t('gameChannel.error', { error: info.error || '' });
            default:
                return installed ? t('gameChannel.installed', { version: installed }) : t('gameChannel.notSetUp');
        }
    }

    // One group per game under its name: Show 23's runtime rows (the table main.js fills, moved here
    // from its place under the launcher row), the game's channel row, and then its Update engine and
    // server and Restore previous engine and server buttons with their messages (main.js shows them).
    // Built once, when the game list is known; a game list without a versioned game leaves the runtime
    // table and buttons where they are. Check for updates stays below all groups: it asks every feed.
    function build() {
        const box = $('game-channels');
        const runtime = $('runtime-parts-table');
        const actions = $('runtime-actions');
        if (!box) return;
        box.textContent = '';
        for (const game of state.games) {
            const group = make('div', 'game-group');
            group.dataset.gameGroup = game.key;
            group.setAttribute('role', 'group');
            const heading = make('h3', 'game-group-h', game.displayName);
            heading.id = 'game-group-' + game.key;
            group.setAttribute('aria-labelledby', heading.id);
            group.appendChild(heading);
            if (game.features?.versions && runtime && !box.contains(runtime)) {
                runtime.setAttribute('aria-labelledby', heading.id);
                group.appendChild(runtime);
            }
            const slot = make('div', 'game-channel-slot');
            slot.id = 'game-channel-slot-' + game.key;
            group.appendChild(slot);
            if (game.features?.versions && actions && !box.contains(actions)) {
                // Read as "MLB The Show 23 Update engine and server".
                for (const button of actions.querySelectorAll('button[id]'))
                    button.setAttribute('aria-labelledby', heading.id + ' ' + button.id);
                group.appendChild(actions);
            }
            box.appendChild(group);
        }
    }

    function render() {
        const box = $('game-channels');
        if (!box) return;
        box.hidden = !state.games.length;
        for (const game of state.games) {
            const info = state.channels[game.key] || {};
            const row = make('div', 'set-row game-channel');
            row.dataset.game = game.key;
            const text = make('div');
            const name = make('span', 'set-name', t('gameChannel.name'));
            name.id = 'game-channel-label-' + game.key;
            text.appendChild(name);
            const help = make('span', 'set-help', line(game, info));
            help.id = 'game-channel-status-' + game.key;
            help.setAttribute('role', 'status');
            text.appendChild(help);
            row.appendChild(text);

            const controls = make('div', 'actions settings-controls');
            const select = make('select');
            select.id = 'game-channel-' + game.key;
            // Read as "MLB The Show 23 Engine and server".
            select.setAttribute('aria-labelledby', 'game-group-' + game.key + ' ' + name.id);
            // "Same as the launcher" names the launcher's channel: what the backend resolves for a game that
            // follows it, else (a game with its own choice, or before the backend answers) Settings' channel.
            const follow = (!info.setting && info.channel) || state.launcher;
            for (const [value, key] of [['', 'gameChannel.follow'], ['stable', 'updateChannel.stable'], ['beta', 'updateChannel.beta']]) {
                const option = make('option', '', value ? t(key) : t(key, { channel: t('updateChannel.' + (follow || 'stable')) }));
                option.value = value;
                select.appendChild(option);
            }
            select.value = info.setting || '';
            select.disabled = !!info.busy;
            select.addEventListener('change', () => choose(game.key, select.value));
            // The same control as Settings > Game > Resolution.
            const wrap = make('div', 'select-wrap');
            wrap.innerHTML = '<svg class="icon" aria-hidden="true" viewBox="0 0 24 24"><use href="#icon-chevron"></use></svg>';
            wrap.appendChild(select);
            controls.appendChild(wrap);

            const download = make('button', 'btn btn-secondary', t('gameChannel.download', { version: info.latest || '' }));
            download.type = 'button';
            download.id = 'game-channel-download-' + game.key;
            download.setAttribute('aria-labelledby', 'game-group-' + game.key + ' ' + download.id);
            download.hidden = info.phase !== 'available';
            download.disabled = !!info.busy || !!window.IS_OFFLINE;
            download.addEventListener('click', () => fetchSet(game.key));
            controls.appendChild(download);
            row.appendChild(controls);
            const slot = $('game-channel-slot-' + game.key);
            slot.textContent = '';
            slot.appendChild(row);
        }
    }

    async function refresh(key) {
        state.channels[key] = await run('get-game-channel', { game: key }) || {};
        return !!state.channels[key].busy;
    }

    // Reads every row again: after the launcher's channel changed (a game that follows it now follows the
    // other one) and once a first start is confirmed (until then the backend may answer nothing).
    async function reread() {
        for (const game of state.games) await refresh(game.key);
        render();
    }

    // main.js passes the launcher's channel whenever it paints Settings.
    function launcherChannel(channel) {
        const value = channel === 'beta' ? 'beta' : 'stable';
        const changed = state.launcher && state.launcher !== value;
        state.launcher = value;
        render();
        return changed ? ready.then(reread) : ready;
    }

    async function follow() {
        if (state.following) return;
        state.following = true;
        try {
            for (let attempt = 0; attempt < 3000; attempt++) {
                let busy = false;
                for (const game of state.games) busy = await refresh(game.key) || busy;
                render();
                if (!busy) break;
                await sleep(POLL_MS);
            }
        } finally { state.following = false; }
    }

    async function check() {
        for (const game of state.games) await run('check-game-channel', { game: game.key });
        await follow();
    }

    async function fetchSet(key) {
        const info = state.channels[key] || {};
        if (!await run('download-game-channel', { game: key, version: info.latest })) {
            state.channels[key] = { ...info, phase: 'error', error: t('gameChannel.busy') };
            render();
            return;
        }
        await follow();
        if (state.channels[key]?.phase === 'ready') document.dispatchEvent(new CustomEvent('game-runtime-ready', { detail: { game: key } }));
    }

    async function choose(key, channel) {
        await run('set-game-channel', { game: key, channel });
        await refresh(key);
        render();
    }

    async function init() {
        let games = [];
        try { games = await run('get-games'); } catch (_) { games = []; }
        state.games = (Array.isArray(games) ? games : [])
            .filter(game => game?.features?.versions || game?.features?.runtimeChannel);
        build();
        for (const game of state.games) await refresh(game.key);
        render();
        $('check-parts')?.addEventListener('click', () => { if (!window.IS_OFFLINE) check(); });
    }

    const ready = init();
    window.GameChannelView = { render, check, refresh: follow, reread, launcherChannel, ready };
})();
