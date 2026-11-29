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

    // Refusals about the show23-pc folder or the install it names: they say which ones, and offer to choose another.
    const SOURCE_PROBLEMS = new Set(['source', 'sameRoot', 'properties', 'noInstall', 'installNotReady', 'runtime',
        'oldRuntime', 'runtimeVerify']);
    const aboutSource = result => !!result?.problem && SOURCE_PROBLEMS.has(result.problem);

    // What a finished or refused import says, in the player's words. `where` adds which show23-pc folder and
    // install it was (the panel already shows them for the folder found before Import).
    function resultText(result, where = true) {
        if (!result) return '';
        if (result.problem) {
            const values = { path: result.install || result.source || '', detail: result.detail || '' };
            const key = 'migration.problem.' + result.problem;
            let text = t(key, values);
            if (text === key) text = t('migration.problem.write', values);
            if (where && aboutSource(result) && result.source) {
                text += ' ' + (result.install ? t('migration.where', { source: result.source, install: result.install })
                    : t('migration.whereFolder', { source: result.source }));
            }
            return text;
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
        // Before Import: the install the folder found names, and what an import of it would refuse.
        show('import-install', info.source && info.install ? t('migration.install', { path: info.install }) : '');
        const checked = info.source && info.problem ?
            { problem: info.problem, detail: info.detail, source: info.source, install: info.install } : null;
        const button = $('import-show23-pc');
        if (button) button.disabled = busy || !info.source || !!checked;
        const pick = $('import-show23-pc-pick');
        if (pick) pick.disabled = busy;
        const result = state.result;
        show('import-result', busy ? progressText() : result ? resultText(result) : resultText(checked, false));
        const replace = $('import-replace-row');
        if (replace) replace.hidden = busy || result?.problem !== 'otherInstall';
        const again = $('import-pick-row');
        if (again) again.hidden = busy || !aboutSource(result || checked);
        const pickAgain = $('import-show23-pc-pick-again');
        if (pickAgain) pickAgain.disabled = busy;

        const card = $('migration-card');
        if (card) {
            card.hidden = !state.card || state.cardDismissed;
            show('migration-card-text', busy ? progressText() : resultText(result));
            const failed = !busy && !!result?.problem;
            $('migration-card-retry').hidden = !failed || !info.pending;
            $('migration-card-pick').hidden = !failed || !aboutSource(result);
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

    async function choose() {
        const folder = await run('browse-folder');
        if (folder) await start({ folder });
    }

    function wire() {
        $('import-show23-pc')?.addEventListener('click', () => start({}).catch(console.error));
        for (const id of ['import-show23-pc-pick', 'import-show23-pc-pick-again', 'migration-card-pick']) {
            $(id)?.addEventListener('click', () => choose().catch(console.error));
        }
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
