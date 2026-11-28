// Import from show23-pc (docs/design.md, Import from show23-pc): Settings > Import from show23-pc, and the card on Home
// for the import a show23-pc update asked for with migrate-from.txt, which runs once on its own.
(function () {
    'use strict';

    const POLL_MS = 250;
    const $ = id => document.getElementById(id);
    const t = (key, values) => window.LauncherI18n ? window.LauncherI18n.t(key, values) : key;
    const run = (command, data) => window.executeCommand(command, data);
    const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
    const state = { info: {}, result: null, running: false, card: false, cardDismissed: false, begun: false };

    function show(id, text) {
        const element = $(id);
        if (!element) return;
        element.textContent = text || '';
        element.hidden = !text;
    }

    // What a finished or refused import says, in the player's words.
    function resultText(result) {
        if (!result) return '';
        if (result.problem) {
            const values = { path: result.install || result.source || '', detail: result.detail || '' };
            const key = 'migration.problem.' + result.problem;
            const text = t(key, values);
            return text === key ? t('migration.problem.write', values) : text;
        }
        if (!result.changed) return t('migration.unchanged', { path: result.install || '' });
        const keys = (result.keys || []).filter(row => row.action === 'copied' || row.action === 'same').length;
        return t('migration.done', { path: result.install || '', count: keys });
    }

    function progressText() {
        return state.info.waiting ? t('migration.waiting') : t('migration.working');
    }

    function render() {
        const info = state.info;
        const busy = !!info.busy || state.running;
        const source = $('import-source');
        if (source) {
            source.textContent = info.source ? t('migration.found', { path: info.source }) : t('migration.notFound');
        }
        const button = $('import-show23-pc');
        if (button) button.disabled = busy || !info.source;
        const pick = $('import-show23-pc-pick');
        if (pick) pick.disabled = busy;
        const result = state.result;
        show('import-result', busy ? progressText() : resultText(result));
        const replace = $('import-replace-row');
        if (replace) replace.hidden = busy || result?.problem !== 'otherInstall';

        const card = $('migration-card');
        if (card) {
            card.hidden = !state.card || state.cardDismissed;
            show('migration-card-text', busy ? progressText() : resultText(result));
            const failed = !busy && !!result?.problem;
            $('migration-card-retry').hidden = !failed || !info.pending;
            $('migration-card-replace').hidden = busy || result?.problem !== 'otherInstall';
            $('migration-card-dismiss').hidden = busy;
            $('migration-card-dismiss').textContent = t(failed ? 'migration.dismiss' : 'migration.ok');
        }
    }

    async function refresh() {
        state.info = await run('get-import-show23-pc') || {};
        if (state.info.result) state.result = state.info.result;
        render();
        return state.info;
    }

    async function start(payload) {
        if (state.running) return;
        state.running = true;
        render();
        try {
            const answer = await run('import-show23-pc', payload);
            if (!answer?.started) {
                state.result = { problem: answer?.blocked === 'source' ? 'source' : 'busy', source: payload.folder || '' };
                return;
            }
            do {
                await sleep(POLL_MS);
                await refresh();
            } while (state.info.busy);
            if (state.result && !state.result.problem) {
                document.dispatchEvent(new CustomEvent('show23-imported', { detail: state.result }));
            }
        } finally {
            state.running = false;
            await refresh();
        }
    }

    function wire() {
        $('import-show23-pc')?.addEventListener('click', () => start({}).catch(console.error));
        $('import-show23-pc-pick')?.addEventListener('click', async () => {
            const folder = await run('browse-folder');
            if (folder) await start({ folder });
        });
        $('import-show23-pc-replace')?.addEventListener('click', () => start({ replace: true }).catch(console.error));
        $('migration-card-retry')?.addEventListener('click', () => start({ automatic: true }).catch(console.error));
        $('migration-card-replace')?.addEventListener('click', () => start({ automatic: state.info.pending, replace: true }).catch(console.error));
        $('migration-card-dismiss')?.addEventListener('click', () => {
            state.cardDismissed = true;
            render();
        });
    }

    async function init() {
        wire();
        await refresh();
    }

    // main.js calls this once the launcher's start is settled (a new version's first start is not):
    // a show23-pc update started this launcher to move over, so import once, on its own, and say how it went.
    async function begin(open) {
        if (!open || state.begun) return;
        state.begun = true;
        const info = await refresh();
        if (info.pending && !info.busy) {
            state.card = true;
            await start({ automatic: true });
        } else if (info.busy) {
            state.card = !!info.pending;
            while (state.info.busy) {
                await sleep(POLL_MS);
                await refresh();
            }
        }
    }

    const ready = init().catch(console.error);
    window.MigrationView = { render, refresh, ready, begin: open => ready.then(() => begin(open)).catch(console.error) };
})();
