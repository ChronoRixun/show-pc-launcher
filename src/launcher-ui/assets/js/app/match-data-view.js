// The read-only Match data view: the fingerprint two players compare before a head-to-head match,
// with each part and where it was read. The launcher reads it on a worker; this polls until done.
(function () {
    'use strict';

    // The game of the tile shown; the button carries it (main.js sets it per tile).
    const game = () => document.getElementById('match-data-open')?.dataset.game || 'show23';
    const POLL_MS = 250;
    const PROBLEMS = new Set(['setup', 'runtime', 'runtimeInUse', 'packs', 'cards']);
    let request = 0;

    const $ = id => document.getElementById(id);
    const t = (key, values) => window.LauncherI18n ? window.LauncherI18n.t(key, values) : key;
    const escapeHtml = value => String(value ?? '').replace(/[&<>"']/g, ch =>
        ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[ch]);
    const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));

    function isOpen() {
        const dialog = $('match-data-dialog');
        return !!dialog && !dialog.hidden;
    }

    function label(key) {
        const pack = /^pack-(\d+)$/.exec(key);
        return pack ? t('matchData.parts.pack', { n: pack[1] }) : t('matchData.parts.' + key);
    }

    // Groups of eight, the first of which is what a match code carries.
    function grouped(digest) {
        return String(digest || '').match(/.{1,8}/g)?.join(' ') || '';
    }

    function render(data) {
        const status = $('match-data-status');
        const digest = $('match-data-digest');
        const table = $('match-data-table');
        const rows = $('match-data-parts');
        if (!status || !digest || !table || !rows) return;
        // While a reading runs, the previous one is not shown: it may be what is being replaced.
        const reading = !data || !!data.busy;
        const parts = !reading && Array.isArray(data.parts) ? data.parts : [];
        $('match-data-refresh').disabled = reading;
        if (reading) status.textContent = t('matchData.reading');
        else if (data.supported === false) status.textContent = t('matchData.unsupported');
        else if (!data.ready) status.textContent = t(PROBLEMS.has(data.problem) ? 'matchData.problem.' + data.problem : 'matchData.problem.runtime');
        else status.textContent = t(data.versus > 0 ? 'matchData.versusYes' : 'matchData.versusNo');
        digest.hidden = reading || !(data.ready && data.digest);
        digest.innerHTML = digest.hidden ? '' : '<span class="k">' + escapeHtml(t('matchData.digest')) + '</span> ' + escapeHtml(grouped(data.digest));
        table.hidden = !parts.length;
        rows.innerHTML = parts.map(part =>
            '<tr data-key="' + escapeHtml(part.key) + '"><td>' + escapeHtml(label(part.key)) + '</td><td class="v">' +
            escapeHtml(part.value) + '</td><td class="s">' + escapeHtml(part.source) + '</td></tr>').join('');
    }

    async function load(refresh) {
        const mine = ++request;
        let data = null;
        try {
            data = await window.executeCommand('get-match-data', { game: game(), refresh: !!refresh });
            while (data && data.busy && mine === request && isOpen()) {
                render(data);
                await sleep(POLL_MS);
                data = await window.executeCommand('get-match-data', { game: game() });
            }
        } catch (error) {
            console.error(error);
            data = { ready: false, problem: 'runtime' };
        }
        if (mine === request && isOpen()) render(data);
        return data;
    }

    function open() {
        const dialog = $('match-data-dialog');
        if (!dialog) return Promise.resolve(null);
        render(null);
        dialog.hidden = false;
        dialog.removeAttribute('inert');
        $('match-data-refresh').focus();
        return load(true);
    }

    function close() {
        const dialog = $('match-data-dialog');
        if (!dialog || dialog.hidden) return;
        request++;
        dialog.hidden = true;
        dialog.setAttribute('inert', '');
        $('match-data-open')?.focus();
    }

    function init() {
        const mods = $('mods');
        if (mods && mods.parentElement && !$('match-data-open')) {
            const button = document.createElement('button');
            button.type = 'button';
            button.id = 'match-data-open';
            button.className = 'btn btn-ghost';
            button.setAttribute('data-i18n', 'matchData.button');
            button.textContent = t('matchData.button');
            mods.parentElement.appendChild(button);
        }
        $('match-data-open')?.addEventListener('click', () => { open(); });
        $('match-data-close')?.addEventListener('click', close);
        $('match-data-refresh')?.addEventListener('click', () => { if (isOpen()) load(true); });
    }

    init();
    window.MatchDataView = { open, close, load };
})();
