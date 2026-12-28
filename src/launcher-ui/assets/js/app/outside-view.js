// The page of an outside game (docs/outside-games.md): made, published and supported by another
// author. It has its own commands (get-outside and companions) and shares no state with our games' tiles.
(function () {
    'use strict';

    const POLL_MS = 400;
    const ERRORS = new Set(['list', 'changed', 'inUse', 'noAccess', 'download', 'space', 'install', 'restore', 'restoreWithdrawn', 'failed']);

    const COPY_PROBLEMS = new Set(['folder', 'image', 'encryptedImage', 'noGame', 'damaged', 'otherGame', 'otherVersion', 'incomplete',
        'path', 'eboot', 'ebootEncrypted', 'ebootFormat', 'ebootOther']);

    const PLAY_ENDS = new Set(['inUse', 'noAccess', 'library', 'savesBusy', 'unreadable', 'program', 'extra', 'withdrawn', 'savesPath', 'room', 'roomForSaves', 'memory', 'eboot', 'copy', 'unexpected', 'launch', 'files']);

    const $ = id => document.getElementById(id);
    const t = (key, values) => window.LauncherI18n ? window.LauncherI18n.t(key, values) : key;
    const run = (command, data) => window.executeCommand(command, data);
    const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));

    const view = { games: [], key: '', latest: {}, asked: new Set(), polling: false, acting: false, filled: '', typed: {} };

    const game = () => view.games.find(entry => entry.key === view.key);
    const shown = () => !!$('outside-page') && !$('outside-page').hidden;
    const state = () => view.latest[view.key] || {};
    const working = status => !!status.work && status.work !== 'idle';

    function setGames(rows) {
        view.games = rows;
        if (!game()) view.key = '';
    }

    // Only what changed is written: a screen reader reads a status line again each time it is written.
    function setText(id, text) {
        if ($(id).textContent !== (text || '')) $(id).textContent = text || '';
        $(id).hidden = !text;
    }

    function megabytes(bytes) {
        return new Intl.NumberFormat(window.LauncherI18n.getLanguage(), {
            style: 'unit', unit: 'megabyte', maximumFractionDigits: 0
        }).format(Math.max(1, Math.round(bytes / 1e6)));
    }

    function gigabytes(bytes) {
        return new Intl.NumberFormat(window.LauncherI18n.getLanguage(), {
            style: 'unit', unit: 'gigabyte', minimumFractionDigits: 1, maximumFractionDigits: 1
        }).format(bytes / 1e9);
    }

    const running = status => status.work === 'starting' || status.work === 'playing';
    // The game's first start copies its large files beside the saves, and its own window doesn't show that.
    const copyingData = status => running(status) && !!status.dataCopying;
    // Between two large files nothing is being copied for a moment, but stopping then has the same effect.
    const halfCopied = status => running(status) && status.dataDone > 0 && status.dataDone < status.dataTotal;

    // What the offered version needs and this PC doesn't have, in one sentence; "" when nothing is missing.
    function lackText(status) {
        const missing = status.latest ? status.lacks || [] : [];
        const join = names => new Intl.ListFormat(window.LauncherI18n.getLanguage(), { type: 'conjunction' }).format(names);
        const features = [['avx2', 'AVX2'], ['fma', 'FMA']].filter(([need]) => missing.includes(need)).map(([, label]) => label);
        const what = [...features.length ? [t('outside.needsProcessor', { features: join(features) })] : [],
            ...missing.includes('directx12') ? [t('outside.needsCard')] : []];
        return what.length ? t('outside.lacks', { version: status.latest, what: join(what) }) : '';
    }

    // One sentence about the program: what is running, else what the signed list said.
    function statusText(status, name) {
        if (status.work === 'checking') return t('outside.checking');
        if (status.work === 'installing') return t('outside.installing');
        if (status.work === 'restoring') return t('outside.restoring');
        if (status.work === 'starting') return t('outside.starting');
        if (copyingData(status)) return t('outside.copyingData', { done: gigabytes(status.dataDone), total: gigabytes(status.dataTotal) });
        if (status.work === 'playing') return t(status.unchecked ? 'outside.playingUnchecked' : 'outside.playing');
        if (status.work === 'settingUp') return t('outside.checkingCopy');
        // The list is asked once more before the first byte comes.
        if (status.work === 'downloading' && !status.total) return t('outside.checking');
        if (status.work === 'downloading') return t('outside.downloading', { done: megabytes(status.done), total: megabytes(status.total) });
        const lacks = lackText(status);
        if (status.withdrawn && status.latest && !lacks) return t('outside.withdrawnOther', { version: status.installed, latest: status.latest });
        // Whatever else there is to say about a way out follows the bad news. "No other version" is only said when
        // the list was read and really has none, and there is none to go back to.
        const withdrawn = status.withdrawn ? t('outside.withdrawn', { version: status.installed }) + ' ' : '';
        if (lacks) return withdrawn + lacks;
        if (status.list === 'needsLauncher') return withdrawn + t('outside.needsLauncher', { version: status.needsVersion, launcher: status.needsLauncher });
        if (withdrawn) return (withdrawn + (status.list === 'notOffered' && (!status.previous || status.previousWithdrawn) && !status.offline ? t('outside.noOther') : '')).trim();
        // With damaged files nothing "still works"; what to do is said below.
        if (status.damaged && !status.latest) return '';
        if (status.latest) return t(status.installed ? 'outside.update' : 'outside.first', { version: status.latest, size: megabytes(status.size), game: name });
        if (status.offline) return t(status.installed ? 'outside.offlineInstalled' : 'outside.offline');
        if (status.list === 'notOffered') return t(status.installed ? 'outside.notOfferedInstalled' : 'outside.notOffered');
        if (status.list === 'upToDate') return t('outside.upToDate');
        return '';
    }

    function render() {
        const desc = game();
        if (!desc || !$('outside-title')) return;
        const status = state();
        const busy = working(status) || view.acting;
        const author = desc.outside.author;
        $('outside-title').textContent = desc.displayName;
        $('outside-console').textContent = desc.console || '';
        $('outside-console').hidden = !desc.console;
        const card = desc.art.card;
        $('outside-card').hidden = !card;
        $('outside-art').hidden = !!card;
        if (card) {
            $('outside-card').setAttribute('src', './assets/img/' + card);
            $('outside-card').setAttribute('srcset', './assets/img/' + card.replace(/\.png$/, '-2x.png') + ' 2x');
        }
        $('outside-art').textContent = 'M' + (/(\d+)/.exec(desc.displayName) || ['', ''])[1];
        $('outside-credit').textContent = t('outside.credit', { author });
        setText('outside-has-server', status.hasServer ? t('outside.hasServer', { author }) : '');
        $('outside-copy').textContent = t('outside.ownCopy', { id: desc.titleId, version: desc.playableVersion });
        setText('outside-original', desc.outside.original ? t('outside.original', { title: desc.outside.original }) : '');
        $('outside-source').textContent = t('outside.source', { author });
        // Only anew for another game or language, so that the link keeps the focus while the page is painted.
        const star = desc.key + ' ' + window.LauncherI18n.getLanguage();
        if (view.star !== star && window.paintStarLine) {
            view.star = star;
            window.paintStarLine($('outside-star'), () => run('open-outside-page', { game: view.key, page: 'project' }));
        }
        setText('outside-version', status.installed ? t('outside.installed', { version: status.installed }) : t('outside.notInstalled'));
        setText('outside-status', statusText(status, desc.displayName));
        const lacks = !!lackText(status);
        $('outside-status').classList.toggle('outside-error', lacks && !working(status));
        // Without our list a damaged version can't be repaired, and neither it nor a withdrawn one "still works".
        setText('outside-error', !ERRORS.has(status.error) ? '' : status.error !== 'list' ? t('outside.error.' + status.error) :
            status.damaged ? t('outside.end.' + (status.playEnd === 'extra' ? 'extraLater' : 'programLater'), { found: status.playFound }) :
                t('outside.error.list') + (status.installed && !status.withdrawn ? ' ' + t('outside.error.listStillWorks') : ''));

        setText('outside-saves-place', status.savesWithLauncher ? t('outside.savesPlace') : '');
        setText('outside-kept', status.kept ? t('outside.kept', { folder: status.kept }) : '');
        // The game itself runs without its local server; only the mode that needs it doesn't.
        setText('outside-server', status.work !== 'playing' ? '' : status.server === 'needsFolder' ? t('outside.serverNeedsFolder') :
            status.server === 'failed' ? t('outside.serverFailed') : '');

        const loading = status.work === 'downloading';
        const copying = copyingData(status);
        $('outside-progress').hidden = !loading && !copying;
        const percent = loading && status.total ? Math.floor(status.done * 100 / status.total) :
            copying ? Math.floor(status.dataDone * 100 / status.dataTotal) : 0;
        const missing = (status.dataTotal || 0) - (status.dataDone || 0);
        // Right after the first download the page also says what comes next.
        setText('outside-first-start', status.installed && !status.setUp && !status.copyProblem && !working(status) ? t('outside.next') :
            status.installed && status.setUp && missing > 0 && !copying ? t('outside.firstStart', { size: gigabytes(missing) }) : '');
        // Said before the first start: the program itself, not the launcher, puts files into the player's folder.
        setText('outside-adds-files', status.installed && status.setUp && status.addsFiles && !running(status) ? t('outside.addsFiles') : '');
        $('outside-progress').setAttribute('aria-valuenow', String(percent));
        $('outside-progress-fill').style.width = percent + '%';

        $('outside-discord-notice').hidden = !status.discordNotice;

        const download = $('outside-download');
        download.hidden = !status.latest || busy || lacks;
        download.textContent = t(!status.installed ? 'outside.download' : status.damaged ? 'outside.repair' : status.withdrawn ? 'outside.switch' : 'outside.updateNow', { version: status.latest });
        $('outside-cancel').hidden = !(loading || status.work === 'installing');
        $('outside-check').hidden = !!status.offline;
        $('outside-check').disabled = busy;
        $('outside-restore').hidden = !status.previous || !!status.previousWithdrawn || busy;
        $('outside-restore').textContent = t('outside.restore', { version: status.previous });
        const playing = status.work === 'starting' || status.work === 'playing';
        $('outside-play').hidden = !status.installed || playing;
        $('outside-play').disabled = busy || !status.setUp || (!!status.damaged && !!status.latest && !lacks);
        $('outside-stop').hidden = !playing;
        // With a playable version, Play is the main button and the download steps back.
        download.classList.toggle('btn-lg', !status.installed);
        const wanted = !status.installed || !!status.withdrawn || !!status.damaged;
        download.classList.toggle('btn-primary', wanted);
        download.classList.toggle('btn-secondary', !wanted);
        // An action clears the last error, so one that is there is always newer than the last Play.
        let end = PLAY_ENDS.has(status.playEnd) && !busy && !status.error ? status.playEnd : '';
        if ((end === 'program' || end === 'extra') && download.hidden) end += 'Later'; // there is no Repair button to point to
        if (end) setText('outside-error', t('outside.end.' + end, { author, code: status.exitCode, found: status.playFound }));
        for (const select of document.querySelectorAll('[data-outside-setting]')) {
            const value = (status.settings || {})[select.dataset.outsideSetting];
            select.closest('.field').hidden = value === undefined;
            if (value !== undefined && document.activeElement !== select) select.value = value;
            select.disabled = playing;
        }
        const problem = COPY_PROBLEMS.has(status.copyProblem) ? status.copyProblem : '';
        // Without the right EBOOT.ELF: one plain sentence and the way to the author's page. This launcher
        // never explains how such a file is made.
        const aboutEboot = problem.startsWith('eboot');
        $('outside-copy-project').hidden = !aboutEboot || !!status.offline;
        setText('outside-copy-status', problem ? t('outside.copy.' + problem, { found: status.copyFound, id: desc.titleId,
            version: desc.playableVersion }) + (aboutEboot ? ' ' + t('outside.copy.askAuthor', { author }) : '') + (status.setUp ? ' ' + t('outside.copy.kept') : '') : status.setUp ? t(status.image ? 'outside.copy.imageFits' : 'outside.copy.fits') : '');
        $('outside-copy-status').classList.toggle('outside-error', !!problem);
        // The saved places are shown once; after that the fields are the player's, also when they come back
        // from another game.
        if (view.filled !== desc.key && status.folder !== undefined) {
            if (view.filled) view.typed[view.filled] = [$('outside-folder').value, $('outside-eboot').value];
            view.filled = desc.key;
            [$('outside-folder').value, $('outside-eboot').value] = view.typed[desc.key] || [status.folder, status.eboot];
        }
        for (const id of ['outside-setup-start', 'outside-folder-pick', 'outside-image-pick', 'outside-eboot-pick']) $(id).disabled = busy;
        $('outside-project').hidden = $('outside-help').hidden = !!status.offline;
        $('outside-release').hidden = !!status.offline || !status.notes;
        $('outside-star').hidden = !!status.offline;
        $('outside-release').textContent = t('outside.release', { version: status.notes });
    }

    // With `again`, a copy that couldn't be used is looked at once more: its drive may be connected now.
    async function refresh(key = view.key, again = false) {
        const answer = await run('get-outside', { game: key, again });
        if (answer) view.latest[key] = answer;
        if (key === view.key) render();
        return view.latest[key] || {};
    }

    // Polls while this page is shown and something runs.
    async function follow() {
        if (view.polling) return;
        view.polling = true;
        try {
            while (shown() && working(await refresh())) await sleep(POLL_MS);
        } finally {
            view.polling = false;
        }
    }

    async function act(command, data = {}) {
        if (view.acting) return;
        view.acting = true;
        render();
        try {
            await run(command, { game: view.key, ...data });
        } finally {
            view.acting = false;
        }
        await refresh();
        await follow();
    }

    // The question before somebody else's program is downloaded for the first time.
    async function download() {
        const desc = game();
        const status = state();
        if (!desc || !status.latest || lackText(status)) return;
        if (!status.installed) {
            const choice = await window.showMessageBox(t('outside.confirmTitle', { game: desc.displayName }),
                t('outside.confirm', { author: desc.outside.author }),
                [{ label: t('common.cancel'), cancel: true }, { label: t('outside.confirmDownload') }]);
            if (choice !== 1) return;
        }
        await act('download-outside', { version: status.latest });
    }

    // A withdrawn version starts only after a question, each time. The launcher may learn of the withdrawal
    // only now, when it asks the list again: then nothing was started yet, and the question follows.
    async function play() {
        const key = view.key;
        if (!state().withdrawn) {
            await act('play-outside');
            if (view.key !== key) return; // the player looks at another game by now
            if (state().playEnd !== 'withdrawn' || !state().withdrawn) return;
        }
        const status = state();
        const choice = await window.showMessageBox(t('outside.playWithdrawnTitle', { version: status.installed }), t('outside.playWithdrawn'),
            [{ label: t('common.cancel'), cancel: true }, { label: t('outside.playAnyway'), danger: true }]);
        if (choice === 1) await act('play-outside', { accepted: status.installed });
    }

    async function stop() {
        const status = await refresh();
        if (copyingData(status) || halfCopied(status)) {
            const choice = await window.showMessageBox(t('outside.stopCopyTitle'), t('outside.stopCopy'),
                [{ label: t('outside.keepCopying'), cancel: true }, { label: t('play.stop'), danger: true }]);
            if (choice !== 1) return;
        }
        await run('stop-outside', { game: view.key });
    }

    async function open(key) {
        view.key = key;
        const status = await refresh(key, true);
        // Ask our list once per run without being told to; after that only on request. A damaged program is
        // looked at again each time, because the cause may be gone.
        if ((!view.asked.has(key) || status.damaged) && !status.offline && !working(status)) {
            view.asked.add(key);
            await act('check-outside');
        } else await follow();
    }

    function bind(id, action) {
        $(id).addEventListener('click', () => Promise.resolve(action()).catch(error => {
            console.error(error);
            window.showToast(t('support.error'), 'error');
        }));
    }

    async function pick(id, command, data) {
        const path = await run(command, data);
        if (path) $(id).value = path;
    }

    async function saveLogs() {
        const answer = await run('save-support-logs', { game: view.key });
        const file = answer?.name || '';
        window.showToast(answer?.success ? t('support.savedLogs', { file,
            folder: t(answer.folder === 'desktop' ? 'support.desktop' : 'support.downloads') }) : t('support.logsError.generic'),
        answer?.success ? 'success' : 'error');
    }

    function start() {
        if (!$('outside-page')) return;
        bind('outside-download', download);
        bind('outside-check', async () => {
            await refresh(view.key, true);
            await act('check-outside');
        });
        bind('outside-cancel', () => run('cancel-outside', { game: view.key }));
        bind('outside-restore', () => act('restore-outside'));
        bind('outside-folder-pick', () => pick('outside-folder', 'browse-folder'));
        bind('outside-image-pick', () => pick('outside-folder', 'browse-file', {
            title: t('outside.chooseImage'), filters: [{ name: '.iso', pattern: '*.iso' }]
        }));
        bind('outside-eboot-pick', () => pick('outside-eboot', 'browse-file', {
            title: t('outside.eboot'), filters: [{ name: 'EBOOT.ELF', pattern: '*.elf' }]
        }));
        bind('outside-setup-start', () => act('setup-outside', {
            folder: $('outside-folder').value.trim(), eboot: $('outside-eboot').value.trim()
        }));
        bind('outside-play', play);
        bind('outside-stop', stop);
        bind('outside-discord-dismiss', async () => {
            await run('save-setting', { key: 'discordPresenceNotice', value: 'dismissed' });
            await refresh();
        });
        bind('outside-saves', () => run('open-outside-saves', { game: view.key }));
        bind('outside-logs', saveLogs);
        for (const select of document.querySelectorAll('[data-outside-setting]')) {
            select.addEventListener('change', () => run('set-outside', { game: view.key, name: select.dataset.outsideSetting, value: select.value })
                .then(() => refresh()).catch(console.error));
        }
        bind('outside-project', () => run('open-outside-page', { game: view.key, page: 'project' }));
        bind('outside-copy-project', () => run('open-outside-page', { game: view.key, page: 'project' }));
        bind('outside-release', () => run('open-outside-page', { game: view.key, page: 'release' }));
        bind('outside-help', () => run('open-outside-page', { game: view.key, page: 'help' }));
    }

    window.OutsideView = { setGames, open, refresh, render, games: () => view.games, current: () => view.key };
    start();
})();
