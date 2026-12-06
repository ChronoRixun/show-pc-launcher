// The Head-to-head page of a game tile: host a friend match or join one by match code.
// The launcher runs the lobby and the game; this page shows get-versus and polls it while the page
// is shown or a match is in progress.
(function () {
    'use strict';

    const POLL_MS = 500;
    const LOBBY = new Set(['preparing', 'hosting', 'connecting', 'waiting', 'accepted']);
    const ERRORS = new Set(['oldLauncher', 'play', 'cards', 'setupBusy', 'verify', 'runtime', 'runtimeNotReady', 'setup',
        'matchData', 'capability', 'udpPort', 'lobbyPort', 'network', 'port', 'code', 'otherGame', 'codeMismatch',
        'address', 'unreachable', 'timeout', 'closed', 'invalid', 'protocol', 'invitation', 'title', 'fingerprint', 'busy', 'changed',
        'hostFailed', 'canceled', 'playFailed', 'active', 'unknown']);
    const REFUSED = new Set(['fingerprint', 'title', 'protocol', 'invitation', 'busy', 'timeout', 'address', 'invalid']);
    const OUTCOMES = new Set(['finished', 'opponentQuit', 'youQuit', 'connectionLost', 'divergence', 'opponentForfeit',
        'closed', 'noResult']);

    const $ = id => document.getElementById(id);
    const t = (key, values) => window.LauncherI18n ? window.LauncherI18n.t(key, values) : key;
    const run = (command, data) => window.executeCommand(command, data);
    const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));

    const view = { game: 'show23', supported: false, name: '', latest: null, localError: '', polling: false, acting: false };

    function shown() {
        const panel = $('versus-panel');
        return !!panel && !panel.hidden;
    }

    function active(state) {
        return !!state && !!state.phase && state.phase !== 'idle';
    }

    function partName(key) {
        const pack = /^pack-(\d+)$/.exec(key || '');
        if (pack) return t('matchData.parts.pack', { n: pack[1] });
        const name = t('matchData.parts.' + key);
        return name === 'matchData.parts.' + key ? key : name;
    }

    function setText(id, text) {
        const element = $(id);
        if (!element) return;
        element.textContent = text || '';
        element.hidden = !text;
    }

    function errorText(id, state) {
        const key = ERRORS.has(id) ? id : 'unknown';
        return t('versus.error.' + key, {
            port: state.port || 3450, part: partName(state.errorPart), detail: state.errorPart || '',
            host: state.hostProtocol || '?', mine: state.protocol || 2
        });
    }

    function names(state) {
        const friend = state.peer && state.peer.player ? state.peer.player : t('versus.yourFriend');
        const you = view.name || t('versus.you');
        return state.role === 'host' ? { host: you, joiner: friend } : { host: friend, joiner: you };
    }

    function statusText(state) {
        if (!state.supported) return t('versus.state.unsupported');
        const phase = state.phase || 'idle';
        const peer = state.peer || {};
        const player = peer.player || t('versus.yourFriend');
        switch (phase) {
            case 'preparing': return t('versus.state.preparing');
            case 'hosting': return t('versus.state.hosting', { port: state.port });
            case 'connecting': return t('versus.state.connecting', { address: peer.address || '' });
            case 'waiting': return t('versus.state.waiting');
            case 'accepted':
                return state.role === 'host' ? t('versus.state.hostAccepted', { player, address: peer.address || '' }) :
                    t('versus.state.joinAccepted', { player });
            case 'starting': return t(state.role === 'host' ? 'versus.state.hostStarting' : 'versus.state.joinStarting');
            case 'playing': return t('versus.state.playing');
        }
        if (state.capability === null || state.capability === undefined) return t('versus.state.checking');
        if (!(state.capability > 0)) return t('versus.state.noCapability');
        if (state.blocked) return errorText(state.blocked, state);
        return t('versus.state.ready');
    }

    function renderCodes(state) {
        const list = $('versus-codes');
        list.textContent = '';
        const rows = state.role === 'host' && ['hosting', 'accepted', 'starting'].includes(state.phase) &&
            Array.isArray(state.addresses) ? state.addresses : [];
        for (const row of rows) {
            const item = document.createElement('li');
            const code = document.createElement('span');
            code.className = 'mono versus-code';
            code.textContent = row.code;
            const kind = document.createElement('span');
            kind.className = 'faint small';
            kind.textContent = t('versus.kind.' + (row.kind || 'internet'));
            const copy = document.createElement('button');
            copy.type = 'button';
            copy.className = 'btn btn-ghost btn-sm';
            copy.textContent = t('versus.copy');
            copy.dataset.code = row.code;
            copy.addEventListener('click', async () => {
                try {
                    const answer = await run('copy-to-clipboard', { text: row.code });
                    if (window.showToast) window.showToast(t(answer && answer.success ? 'versus.copied' : 'support.copyFailed'),
                        answer && answer.success ? 'success' : 'error');
                } catch (error) { console.error(error); }
            });
            for (const part of [code, kind, copy]) item.appendChild(part);
            list.appendChild(item);
        }
        if (!rows.length && state.role === 'host' && state.phase === 'hosting') {
            const item = document.createElement('li');
            item.textContent = t('versus.noAddress');
            list.appendChild(item);
        }
        list.hidden = !list.childNodes.length;
    }

    function render(state = view.latest) {
        if (!state || !$('versus-status')) return;
        const phase = state.phase || 'idle';
        const role = state.role || '';
        const idle = phase === 'idle';
        const capable = !!state.supported && state.capability > 0;
        const blocked = !!state.blocked || !capable || view.acting;

        setText('versus-status', statusText(state));
        const error = view.localError ? errorText(view.localError, state) : state.error ? errorText(state.error, state) : '';
        setText('versus-alert-text', error);
        $('versus-alert').hidden = !error;

        const together = ['accepted', 'starting', 'playing'].includes(phase);
        $('versus-teams').hidden = !together;
        if (together) $('versus-teams-text').textContent = t('versus.teams.text', names(state));

        const outcome = idle && OUTCOMES.has(state.outcome) ? state.outcome : '';
        const playing = phase === 'playing' || phase === 'starting';
        $('versus-match').hidden = !playing && !outcome;
        $('versus-match-text').textContent = outcome ? t('versus.state.over', { outcome: t('versus.outcome.' + outcome) }) :
            playing ? t(state.match && state.match.connected ? 'versus.state.connected' : 'versus.state.notConnected') : '';
        $('versus-done').hidden = !outcome;

        renderCodes(state);
        const refused = role === 'host' && state.refused && phase === 'hosting' ?
            t('versus.refused.line', { address: state.refused.address,
                reason: t('versus.refused.' + (REFUSED.has(state.refused.reason) ? state.refused.reason : 'invalid'),
                    { part: partName(state.refused.part) }) }) : '';
        setText('versus-host-state', refused);
        setText('versus-join-state', '');

        $('versus-host').hidden = !idle;
        $('versus-host').disabled = blocked;
        $('versus-port').disabled = !idle || blocked;
        $('versus-start').hidden = !(role === 'host' && phase === 'accepted');
        $('versus-start').disabled = view.acting || !state.peer?.connection;
        $('versus-stop-host').hidden = !(role === 'host' && LOBBY.has(phase));
        $('versus-join').hidden = !idle;
        $('versus-join').disabled = blocked;
        $('versus-target').disabled = !idle || blocked;
        $('versus-leave').hidden = !(role === 'join' && LOBBY.has(phase));
        $('versus-host-panel').classList.toggle('dim', !idle && role !== 'host');
        $('versus-join-panel').classList.toggle('dim', !idle && role !== 'join');
        paintButton();
    }

    // The tile's Head-to-head button: only when the game has it and its engine can play it.
    function paintButton() {
        const button = $('versus-open');
        if (!button) return;
        const state = view.latest;
        button.hidden = !view.supported || !state || !state.supported || !(state.capability > 0 || active(state));
        button.dataset.game = view.game;
    }

    async function load(refresh) {
        const game = view.game;
        let state = null;
        try { state = await run('get-versus', { game, refresh: !!refresh }); }
        catch (error) { console.error(error); }
        if (game !== view.game) return view.latest;
        view.latest = state || { supported: false };
        render();
        paintButton();
        return view.latest;
    }

    async function poll() {
        if (view.polling) return;
        view.polling = true;
        try {
            while (shown() || active(view.latest) || (view.latest && view.latest.checking)) {
                await sleep(POLL_MS);
                await load(false);
            }
        } finally {
            view.polling = false;
        }
    }

    async function act(command, data) {
        view.localError = '';
        view.acting = true;
        render();
        try {
            const answer = await run(command, { game: view.game, ...(data || {}) });
            if (answer && answer.started === false && answer.error) view.localError = answer.error;
            if (command === 'start-versus' && answer === false) view.localError = 'closed';
            return answer;
        } catch (error) {
            console.error(error);
            view.localError = 'network';
            return null;
        } finally {
            view.acting = false;
            await load(false);
            poll().catch(console.error);
        }
    }

    // Both players need the same version: main.js offers a game update first, as Play does.
    async function updateFirst() {
        return !window.beforeGamePlay || await window.beforeGamePlay(view.game);
    }

    async function host() {
        const text = String($('versus-port').value || '').trim();
        const port = /^\d{4,5}$/.test(text) ? Number(text) : NaN;
        if (!(port >= 1024 && port <= 65535)) {
            view.localError = 'port';
            render();
            return null;
        }
        if (!await updateFirst()) return null;
        return act('host-versus', { port });
    }

    async function join() {
        if (!await updateFirst()) return null;
        return act('join-versus', { target: String($('versus-target').value || '') });
    }

    // Called by main.js when a tile is painted: remembers the game and the player's name and
    // updates the Head-to-head button.
    async function tile(desc, name) {
        const key = desc && desc.key;
        if (!key) return null;
        if (key !== view.game) {
            view.latest = null;
            view.localError = '';
        }
        view.game = key;
        view.name = name || '';
        view.supported = !!(desc.features && desc.features.versus);
        if (!view.supported) {
            paintButton();
            return null;
        }
        const state = await load(false);
        if (state && state.checking) poll().catch(console.error);
        return state;
    }

    async function open(key) {
        if (key) view.game = key;
        view.localError = '';
        const state = await load(true);
        poll().catch(console.error);
        return state;
    }

    function init() {
        const bindClick = (id, handler) => {
            const element = $(id);
            if (element) element.addEventListener('click', () => { Promise.resolve(handler()).catch(console.error); });
        };
        bindClick('versus-host', host);
        bindClick('versus-join', join);
        bindClick('versus-start', () => act('start-versus', { connection: view.latest?.peer?.connection }));
        bindClick('versus-stop-host', () => act('cancel-versus'));
        bindClick('versus-leave', () => act('cancel-versus'));
        bindClick('versus-done', () => act('cancel-versus'));
        bindClick('versus-match-data', () => window.MatchDataView && window.MatchDataView.open());
        const target = $('versus-target');
        if (target) target.addEventListener('keydown', event => {
            if (event.key === 'Enter' && !event.isComposing && !$('versus-join').disabled && !$('versus-join').hidden) {
                event.preventDefault();
                join().catch(console.error);
            }
        });
    }

    init();
    window.VersusView = { tile, open, load, render, state: () => view.latest };
})();
