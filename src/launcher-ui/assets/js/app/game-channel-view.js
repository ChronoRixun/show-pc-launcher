// The same game update controls are available in Set up and Game Settings.
(function () {
    'use strict';

    const POLL_MS = 400;
    const $ = id => document.getElementById(id);
    const t = (key, values) => window.LauncherI18n ? window.LauncherI18n.t(key, values) : key;
    const run = (command, data) => window.executeCommand(command, data);
    const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
    const state = { games: [], channels: {}, following: null, launcher: '', cleanupNotice: '', acknowledgedCleanup: '' };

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

    function pendingTrial(info) {
        return t(info.requiresOnline ? 'show26.pendingOnline' : 'show26.pending',
            { version: info.trialVersion || info.latest });
    }

    function line(info, installed, source) {
        if (!installed && info.cached && ['idle', 'offline', 'unpublished', 'up-to-date'].includes(info.phase))
            return t(info.firstInstall ? 'gameChannel.cachedForInstall' : 'gameChannel.cachedForSetup', { version: info.cached });
        switch (info.phase) {
            case 'checking': return t('gameChannel.checking');
            case 'installing': return t('gameChannel.installing');
            case 'up-to-date': return info.installed || info.bundled ? t('settings.upToDate') :
                t('gameChannel.ready', { version: info.latest });
            case 'available': return info.multipart && !info.missing ? t('show26.cachedParts', { version: info.latest }) :
                info.game === 'show26' && !info.missing ? t('show26.cachedZip', { version: info.latest }) :
                t('gameChannel.available', { version: info.latest, size: size(info.missing) });
            case 'downloading': {
                const percent = info.total ? Math.floor(100 * info.done / info.total) : 0;
                return window.LauncherI18n.downloadProgress(t('gameChannel.downloading', { version: info.latest, percent }), info);
            }
            case 'ready': return t(info.multipart && info.hasRun ? 'show26.partsReady' :
                info.game === 'show26' ? 'show26.downloaded' : 'gameChannel.ready',
                { version: info.latest || info.bundled });
            case 'cleaning': return t('show26.cleaning');
            case 'unpacking':
            case 'preparing': return window.LauncherI18n.show26Work(info.work || {}).text;
            case 'confirming': return t('play.confirming');
            case 'pending': return pendingTrial(info);
            case 'unpublished': return t(info.game === 'show26' ? 'show26.unpublished' : 'gameChannel.unpublished');
            case 'offline': return t('gameChannel.offline');
            case 'error':
                if (info.game === 'show26' && info.code) return window.LauncherI18n.show26SetupError(info) || info.error;
                return info.error === 'install-failed' ? t('gameChannel.installFailed') :
                    t('gameChannel.error', { error: info.error || '' });
            default: return info.checkNote ? t('gameCheck.unavailable') : source || t(window.IS_OFFLINE ? 'gameChannel.offline' :
                installed ? 'settings.notChecked' : 'settings.noVersion');
        }
    }

    function runtimeActions(game, heading, details, controls) {
        const buttons = make('div', 'actions');
        buttons.id = 'runtime-action-buttons-' + game.key;
        buttons.hidden = true;
        for (const [operation, id] of [['update', 'settings-update-runtime'], ['rollback', 'settings-rollback-runtime']]) {
            const button = make('button', operation === 'update' ? 'btn btn-secondary' : 'update-link');
            button.type = 'button';
            button.id = id + '-' + game.key;
            button.hidden = true;
            if (operation === 'update') button.setAttribute('data-i18n', 'runtimeChange.update');
            button.setAttribute('aria-labelledby', heading + ' ' + button.id);
            button.textContent = t('runtimeChange.' + operation);
            button.addEventListener('click', () => document.dispatchEvent(new CustomEvent('game-runtime-action', {
                detail: { game: game.key, button: button.id, operation }
            })));
            (operation === 'update' ? buttons : details).appendChild(button);
        }
        controls.appendChild(buttons);
        for (const id of ['settings-runtime-note', 'settings-runtime-result']) {
            const note = make('p');
            note.id = id + '-' + game.key;
            note.hidden = true;
            if (id === 'settings-runtime-result') note.setAttribute('role', 'status');
            details.appendChild(note);
        }
    }

    function build() {
        const box = $('game-channels');
        if (!box) return;
        for (const game of state.games) {
            const group = make('div', 'game-group');
            group.dataset.gameGroup = game.key;
            group.setAttribute('role', 'group');
            const name = make('span', '', game.displayName);
            name.id = 'game-group-' + game.key;
            name.hidden = true;
            group.appendChild(name);
            group.setAttribute('aria-labelledby', name.id);

            const channel = make('div', 'set-row game-channel-row');
            const channelText = make('div');
            const label = make('label');
            label.setAttribute('for', 'game-channel-' + game.key);
            label.setAttribute('data-i18n', 'updateChannel.label');
            label.textContent = t('updateChannel.label');
            const help = make('p', 'set-help', t('gameChannel.help'));
            help.id = 'game-channel-help-' + game.key;
            help.setAttribute('data-i18n', 'gameChannel.help');
            channelText.appendChild(label);
            channelText.appendChild(help);
            channel.appendChild(channelText);
            const wrap = make('div', 'select-wrap');
            wrap.innerHTML = '<svg class="icon" aria-hidden="true" viewBox="0 0 24 24"><use href="#icon-chevron"></use></svg>';
            const select = make('select');
            select.id = 'game-channel-' + game.key;
            select.setAttribute('aria-describedby', help.id);
            for (const value of ['', 'stable', 'beta']) {
                const option = make('option');
                option.value = value;
                select.appendChild(option);
            }
            select.addEventListener('change', () => choose(game.key, select.value));
            wrap.appendChild(select);
            channel.appendChild(wrap);
            group.appendChild(channel);

            const row = make('div', 'set-row update-row game-version-row');
            const text = make('div');
            const version = make('h3', 'set-name update-version');
            version.id = 'game-channel-version-' + game.key;
            text.appendChild(version);
            if (game.features.preview) {
                const bar = make('div', 'progress stage-progress');
                bar.id = 'show26-work';
                bar.hidden = true;
                bar.setAttribute('role', 'progressbar');
                bar.setAttribute('aria-valuemin', '0');
                bar.setAttribute('aria-valuemax', '100');
                bar.setAttribute('data-i18n-aria', 'settings.updates');
                bar.setAttribute('aria-label', t('settings.updates'));
                bar.appendChild(make('i'));
                text.appendChild(bar);
            }
            const status = make('span', 'set-help');
            status.id = 'game-channel-status-' + game.key;
            status.setAttribute('role', 'status');
            text.appendChild(status);
            const details = make('div', 'update-details');
            text.appendChild(details);
            const local = make('div', 'download-file');
            local.id = 'game-channel-import-' + game.key;
            local.hidden = true;
            details.appendChild(local);
            row.appendChild(text);

            const controls = make('div', 'update-controls');
            const slot = make('div', 'actions settings-controls');
            slot.id = 'game-channel-slot-' + game.key;
            controls.appendChild(slot);
            const download = make('button', 'btn btn-secondary');
            download.type = 'button';
            download.id = 'game-channel-download-' + game.key;
            download.setAttribute('aria-labelledby', name.id + ' ' + download.id);
            download.addEventListener('click', () => fetchSet(game.key));
            slot.appendChild(download);
            if (game.commands?.changeRuntime || game.features.versions) runtimeActions(game, name.id, details, controls);
            const check = make('button', 'btn btn-secondary btn-sm');
            check.type = 'button';
            check.id = 'game-check-parts-' + game.key;
            check.innerHTML = '<svg class="icon" aria-hidden="true" viewBox="0 0 24 24"><use href="#icon-refresh"></use></svg><span></span>';
            check.addEventListener('click', () => {
                check.disabled = true;
                checkGame(game.key).catch(console.error).finally(render);
            });
            controls.appendChild(check);
            row.appendChild(controls);
            group.appendChild(row);
            if (game.features.preview) {
                const restore = make('button', 'update-link');
                restore.id = 'settings-restore-show26';
                restore.type = 'button';
                restore.hidden = true;
                restore.setAttribute('aria-labelledby', name.id + ' ' + restore.id);
                restore.addEventListener('click', () => switchShow26('restore', state.channels[game.key].restore));
                details.appendChild(restore);
                const cleanup = make('div', 'set-row show26-cleanup-row update-details');
                cleanup.id = 'show26-cleanup-row';
                group.appendChild(cleanup);
                for (const [id, handler] of [['settings-cleanup-show26', cleanShow26],
                    ['settings-open-show26-archive', () => run('open-show26-archive')]]) {
                    const button = make('button', 'update-link');
                    button.id = id;
                    button.type = 'button';
                    button.hidden = true;
                    button.setAttribute('aria-labelledby', name.id + ' ' + id);
                    button.addEventListener('click', handler);
                    cleanup.appendChild(button);
                }
                for (const name of ['show26-confirmation', 'show26-update-note', 'show26-kept-space',
                    'show26-cleanup-note', 'show26-cleanup-retry', 'show26-legacy-review']) {
                    const note = make('p');
                    note.id = name;
                    note.hidden = true;
                    if (name === 'show26-confirmation' || name === 'show26-cleanup-note') note.setAttribute('role', 'status');
                    (['show26-confirmation', 'show26-update-note'].includes(name) ? details : cleanup).appendChild(note);
                }
            }
            box.appendChild(group);
        }
    }

    // The bar above the pages shows the same work while Update and play runs. One bar is enough.
    function paintWork(work, shownAbove) {
        const bar = $('show26-work');
        bar.hidden = !work || !!shownAbove;
        const percent = work && window.LauncherI18n.show26Work(work).percent;
        const measured = percent !== undefined;
        bar.setAttribute('aria-busy', String(!bar.hidden && !measured));
        if (measured) bar.setAttribute('aria-valuenow', String(percent));
        else bar.removeAttribute('aria-valuenow');
        bar.querySelector('i').style.width = measured ? percent + '%' : '';
    }

    function render() {
        const box = $('game-channels');
        if (!box) return;
        for (const game of state.games) {
            const info = state.channels[game.key] || {};
            const installed = info.multipart ? info.installed : window.launcherRuntimeVersion?.(game, info) || info.installed;
            const source = window.launcherRuntimeSource?.(game) || {};
            const version = $('game-channel-version-' + game.key);
            const name = $('game-group-' + game.key);
            const preview = game.features.preview;
            version.textContent = t(preview ? 'show26.packageVersion' : 'gameChannel.name') + ' ' + (installed || '—') +
                (info.testBuild ? ' · ' + t('testKit.label') : '');
            const status = $('game-channel-status-' + game.key);
            const message = line(info, installed, source.text);
            const confirming = preview && ['pending', 'confirming'].includes(info.phase);
            const text = confirming ? '' : message;
            if (status.textContent !== text) status.textContent = text;
            status.hidden = !text;
            status.title = source.hint || '';

            if (preview) paintWork(info.work, window.launcherUpdating?.(game.key));

            const select = $('game-channel-' + game.key);
            // For an override, the backend's effective channel belongs to the game.
            const follow = (!info.setting && info.channel) || state.launcher;
            for (const [index, key] of ['gameChannel.follow', 'updateChannel.stable', 'updateChannel.beta'].entries()) {
                const label = t(key, { channel: t('updateChannel.' + (follow || 'stable')) });
                if (select.options[index].textContent !== label) select.options[index].textContent = label;
            }
            if (select.value !== (info.setting || '')) select.value = info.setting || '';
            select.disabled = !!info.busy || !!info.blocked;

            const download = $('game-channel-download-' + game.key);
            download.textContent = t('gameChannel.download', { version: info.latest || '' });
            download.hidden = info.phase !== 'available' && !(info.phase === 'error' && info.downloadAssets?.length);
            download.disabled = !!info.busy || !!info.blocked || !!window.IS_OFFLINE;
            const check = $('game-check-parts-' + game.key);
            check.querySelector('span').textContent = t('settings.check');
            check.disabled = !!info.busy || !!info.blocked || !!window.IS_OFFLINE;
            const slot = $('game-channel-slot-' + game.key);
            window.DownloadedFile?.render($('game-channel-import-' + game.key), info.kitAccess ?
                { ...info, blocked: info.busy || info.kitBlocked } : info, {
                enabled: ['available', 'error'].includes(info.phase) && !info.busy,
                local: !!info.kitAccess,
                choose: files => useDownloadedFile(game, files, info),
                release: () => run('open-game-release', { game: game.key, version: info.latest })
            });
            if (preview) {
                const action = (id, shown, label, handler) => {
                    let button = $(id);
                    if (!button && !shown) return;
                    if (!button) {
                        button = make('button', 'btn btn-secondary');
                        button.id = id;
                        button.type = 'button';
                        button.setAttribute('aria-labelledby', name.id + ' ' + id);
                        button.addEventListener('click', handler);
                        slot.appendChild(button);
                    }
                    button.hidden = !shown;
                    button.textContent = label;
                    button.disabled = id !== 'settings-cancel-show26' && !!info.blocked;
                };
                const update = info.phase === 'ready' && info.multipart && info.hasRun;
                action('settings-update-show26', update, t('show26.update'),
                    () => switchShow26('update', state.channels[game.key].latest));
                action('settings-setup-show26', info.phase === 'ready' && !update,
                    t(info.reopen ? 'show26.reopen' : info.hasRun ? 'show26.setupAgain' : 'game.setup'),
                    () => document.dispatchEvent(new CustomEvent('show26-package-setup', {
                        detail: { version: state.channels[game.key].latest }
                    })));
                action('settings-cancel-show26', info.downloadCancelable, t('common.cancel'),
                    () => run('cancel-game-channel', { game: game.key }));
                const restore = $('settings-restore-show26');
                restore.hidden = !info.restore;
                restore.disabled = !!info.blocked;
                restore.textContent = info.restore ? t('show26.restore') + ' (' + info.restore + ')' : '';
                const confirmation = $('show26-confirmation');
                const confirmationText = confirming ? message : info.trialVersion ? pendingTrial(info) : '';
                if (confirmation.textContent !== confirmationText) confirmation.textContent = confirmationText;
                confirmation.hidden = !confirmationText;
                const note = $('show26-update-note');
                note.hidden = info.multipart ? !(info.phase === 'pending' && info.error) :
                    info.phase !== 'ready' || !info.hasRun;
                note.textContent = info.multipart ? window.LauncherI18n.show26SetupError(info) || info.error || '' : t(info.reopen ? 'show26.reopenNote' :
                    info.carryOver ? 'show26.carryUpdateNote' : 'show26.updateNote', {
                    version: info.latest, previous: installed
                });
                const space = $('show26-kept-space');
                space.hidden = !info.keptBytes;
                space.textContent = t('show26.keptSpace', { size: size(info.keptBytes) });
                const cleanup = $('settings-cleanup-show26');
                cleanup.hidden = !info.canClean;
                cleanup.disabled = !!info.blocked;
                cleanup.textContent = t('show26.cleanup');
                const archive = $('settings-open-show26-archive');
                archive.hidden = !info.archivedSaves;
                archive.textContent = t('show26.openArchive');
                const retry = $('show26-cleanup-retry');
                retry.hidden = !info.cleanupRetry;
                retry.textContent = t('show26.cleanupRetry');
                renderCleanupNotice(info);
                const legacy = $('show26-legacy-review');
                legacy.hidden = !info.legacyReview;
                legacy.textContent = t('show26.legacyReview', { count: info.legacyReview });
                legacy.title = info.legacyReviewPath || '';
                $('show26-cleanup-row').hidden = [space, cleanup, archive, retry, legacy, $('show26-cleanup-note')].every(node => node.hidden);
            }
        }
        document.dispatchEvent(new CustomEvent('game-channel-rendered'));
    }

    function mount(key, target) {
        const box = $('game-channels');
        const setup = $('setup-game-updates');
        if (!box) return;
        let active;
        for (const game of state.games) {
            const group = $('game-channel-' + game.key).closest('.game-group');
            const destination = target && game.key === key ? target : box;
            if (group.parentElement !== destination) {
                const focus = group.contains(document.activeElement) && document.activeElement;
                destination.appendChild(group);
                if (destination === target && focus) focus.focus({ preventScroll: true });
            }
            if (destination === target) active = group;
        }
        if (setup) setup.hidden = target !== setup || !active;
        if (active && key === 'show26') renderCleanupNotice(state.channels[key] || {});
    }

    function renderCleanupNotice(info) {
        const note = $('show26-cleanup-note');
        if (info.cleanupNotice) state.cleanupNotice = info.cleanupNotice;
        else state.acknowledgedCleanup = '';
        const bytes = Number(state.cleanupNotice);
        note.hidden = !bytes;
        if (!bytes) return;
        const gb = bytes / (1024 ** 3);
        const text = t('show26.cleanupRemoved', { size: gb >= 1 ? t('show26.gb', { size: gb.toFixed(1) }) : size(bytes) });
        if (note.textContent !== text) note.textContent = text;
        if ((note.closest('.page')?.hidden !== false) || !info.cleanupNotice || info.cleanupNotice === state.acknowledgedCleanup) return;
        state.acknowledgedCleanup = info.cleanupNotice;
        run('ack-show26-cleanup', { notice: info.cleanupNotice });
    }

    async function cleanShow26() {
        const key = 'show26.cleanup';
        const choice = await window.showMessageBox(t(key), t('show26.cleanupConfirm'),
            [{ label: t('common.cancel'), cancel: true }, { label: t(key), danger: true }]);
        if (choice !== 1) return;
        if (!await run('cleanup-show26')) {
            window.showToast(t('gameChannel.busy'), 'error');
            return;
        }
        await follow();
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

    async function followChannels() {
        for (let attempt = 0; attempt < 3000; attempt++) {
            let busy = false;
            for (const game of state.games) busy = await refresh(game.key) || busy;
            render();
            if (!busy) break;
            await sleep(POLL_MS);
        }
    }

    function follow() {
        if (!state.following) state.following = followChannels().finally(() => { state.following = null; });
        return state.following;
    }

    async function check() {
        for (const game of state.games) await run('check-game-channel', { game: game.key });
        await follow();
    }

    async function checkGame(key) {
        if (!await run('check-game-channel', { game: key })) {
            state.channels[key] = { ...state.channels[key], phase: 'error', error: t('gameChannel.checkFailed') };
            render();
            return;
        }
        await followGame(key);
    }

    async function checkGameQuiet(key, reason) {
        if (!await run('check-game-channel', { game: key, reason })) return null;
        return followGame(key);
    }

    // Play's check. Right after the launcher opens, the page may not know about updates yet, and a busy launcher
    // refuses the check: tried again until `over` says that Play has waited long enough.
    async function checkForPlay(key, over) {
        // What the page holds from that moment is no answer either: a busy launcher names no update.
        if (!state.channels[key] || state.channels[key].blocked) await refresh(key);
        while (!over() && (state.channels[key]?.blocked || Date.now() >= (state.channels[key]?.update?.playAfter || 0))) {
            if (await run('check-game-channel', { game: key, reason: 'play' })) return followGame(key);
            if (!state.channels[key]?.blocked) await refresh(key);
            if (!state.channels[key]?.blocked) return null;
            await sleep(POLL_MS);
            await refresh(key);
        }
        return null;
    }

    async function followGame(key, each) {
        for (;;) {
            const busy = await refresh(key);
            render();
            each?.(state.channels[key]);
            if (!busy) return state.channels[key];
            await sleep(POLL_MS);
        }
    }

    // The start-up check (docs/game-channel.md#update-notice): the backend asks the feed only when its
    // last result for the game's channel is missing or three hours old, and never offline.
    async function backgroundCheck(key) {
        await refresh(key);
        render();
        // Reading Show 26's status starts a short clean-up of old packages, and no check starts while it runs.
        for (let tries = 0; state.channels[key]?.update?.due; ++tries) {
            const { blocked } = state.channels[key];
            if (await run('check-game-channel', { game: key, background: true })) return followGame(key);
            if (!blocked || tries >= 50) break;
            await sleep(POLL_MS);
            await refresh(key);
        }
        return state.channels[key];
    }

    async function useDownloadedFile(game, files, info) {
        const ordinary = () => fetchSet(game.key, files, info.latest);
        if (!info.kitAccess || files.length !== 1) return ordinary();
        const kit = (action, data) => run('game-test-kit', { game: game.key, action, ...data });
        const receipt = async phase => {
            for (;;) {
                const reply = await kit('status');
                if (reply?.phase !== phase) return reply;
                await sleep(POLL_MS);
            }
        };
        const failure = reply => window.showToast(reply?.error || t('testKit.failed'), 'error');
        if (!await kit('inspect', { downloadFiles: files })) return failure();
        const offer = await receipt('checking');
        if (offer?.phase === 'ordinary') {
            if (info.downloadAssets?.length && !window.IS_OFFLINE) return ordinary();
            return failure({ error: t('testKit.noOffer') });
        }
        if (offer?.phase !== 'confirm') return failure(offer);

        const consent = await window.showMessageBox(t('testKit.label'), t('testKit.confirm', {
            title: offer.title, game: game.displayName, version: offer.version, base: offer.base
        }), [{ label: t('common.cancel'), cancel: true, focus: true }, t('testKit.install')]);
        if (consent !== 1) {
            await kit('cancel', { ticket: offer.ticket });
            return;
        }
        if (!await kit('confirm', { ticket: offer.ticket })) {
            await kit('cancel', { ticket: offer.ticket });
            return failure();
        }
        const result = await receipt('installing');
        await followGame(game.key);
        if (result?.phase !== 'installed') return failure(result);
        document.dispatchEvent(new CustomEvent('game-runtime-ready', { detail: { game: game.key } }));
    }

    async function fetchSet(key, files, offeredVersion, activate = false) {
        const info = state.channels[key] || {};
        const payload = { game: key, version: offeredVersion || info.latest };
        if (files) payload.downloadFiles = files;
        if (activate) payload.activate = true;
        if (!await run('download-game-channel', payload)) {
            if (files) return window.showToast(t('downloadedFile.unavailable'), 'error');
            state.channels[key] = { ...info, phase: 'error', error: t('gameChannel.busy') };
            render();
            return false;
        }
        if (activate) await followGame(key);
        else await follow();
        if (!activate && state.channels[key]?.phase === 'ready')
            document.dispatchEvent(new CustomEvent('game-runtime-ready', { detail: { game: key } }));
        return true;
    }

    async function switchShow26(action, version) {
        if (!await run(action + '-show26-package', { version })) {
            state.channels.show26 = { ...state.channels.show26, phase: 'error', error: t('gameChannel.busy') };
            render();
            return;
        }
        await follow();
        document.dispatchEvent(new CustomEvent('game-runtime-ready', { detail: { game: 'show26' } }));
    }

    async function choose(key, channel) {
        await run('set-game-channel', { game: key, channel });
        await refresh(key);
        render();
        // Whether the game can update to a downloaded set depends on its channel.
        document.dispatchEvent(new CustomEvent('game-runtime-ready', { detail: { game: key } }));
    }

    async function init() {
        let games = [];
        try { games = await run('get-games'); } catch (_) { games = []; }
        if (!Array.isArray(games) || !games.length)
            games = [{ key: 'show23', displayName: 'MLB The Show 23', features: { versions: true } }];
        state.games = games.filter(game => (game?.features?.versions || game?.features?.runtimeChannel) &&
            !(game.key === 'show26' && game.wine));
        build();
        for (const game of state.games) await refresh(game.key);
        render();
        // The page was loaded again in the middle of a Show 26 update: go on following it.
        if (['downloading', 'unpacking', 'preparing'].includes(state.channels.show26?.phase))
            void followGame('show26').then(() => document.dispatchEvent(
                new CustomEvent('game-runtime-ready', { detail: { game: 'show26' } }))).catch(console.error);
        $('check-parts')?.addEventListener('click', () => { if (!window.IS_OFFLINE) check(); });
    }

    const ready = init();
    window.GameChannelView = { mount, render, check, checkGame, fetchSet, line, size, refresh: follow, reread, launcherChannel, ready,
        followGame, checkGameQuiet, checkForPlay, backgroundCheck, info: key => state.channels[key] };
})();
