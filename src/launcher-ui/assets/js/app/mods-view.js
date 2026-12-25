// Manages local content packs and shared roster saves.
(function () {
    'use strict';

    const state = {};
    const escapeHtml = value => String(value ?? '').replace(/[&<>"']/g, ch =>
        ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[ch]);

    function t(key, variables) {
        return window.LauncherI18n ? window.LauncherI18n.t(key, variables) : key;
    }

    function backendId(gameId) {
        return gameId;
    }

    function run(command, payload) {
        return window.executeCommand(command, payload);
    }

    function panel(gameId) {
        return document.getElementById(`${gameId}-mods-panel`);
    }

    function getState(gameId) {
        if (!state[gameId]) {
            state[gameId] = { data: null, request: 0, importing: null, rosterBusy: false, rosterStatus: null };
        }
        return state[gameId];
    }

    function formatSize(bytes) {
        if (!bytes) return '0 KB';
        const units = ['B', 'KB', 'MB', 'GB'];
        let value = bytes;
        let unit = 0;
        while (value >= 1024 && unit < units.length - 1) {
            value /= 1024;
            unit++;
        }
        return `${value < 10 && unit > 0 ? value.toFixed(1) : Math.round(value)} ${units[unit]}`;
    }

    function reportError(error) {
        console.error(error);
        window.showToast(String((error && error.message) || error), 'error');
    }

    function icon(name) {
        return '<svg class="icon" aria-hidden="true" viewBox="0 0 24 24"><use href="#icon-' + name + '"></use></svg>';
    }

    // Show 24's face import: how many faces the built-in pack carries.
    function faceCount(faces) {
        return (faces?.updated || 0) + (faces?.newMatched || 0);
    }

    function rowHTML(gameId, mod, index, count) {
        const builtin = !!mod.builtin;
        const title = builtin ? t('mods.faces.title') : (mod.title || mod.name);
        const focus = action => 'data-focus="' + escapeHtml('mod-' + mod.name + '-' + action) + '"';
        const fileText = mod.folders > 0
            ? t(mod.folders === 1
                ? (mod.files === 1 ? 'mods.folderFileCountOneEach' : 'mods.folderFileCountOneFolder')
                : (mod.files === 1 ? 'mods.folderFileCountOneFile' : 'mods.folderFileCount'),
                { folders: mod.folders, files: mod.files || 0, size: formatSize(mod.size) })
            : t(mod.files === 1 ? 'mods.fileCountOne' : 'mods.fileCount', { count: mod.files || 0, size: formatSize(mod.size) });
        const details = [
            builtin && t('mods.faces.rowDetails', { count: faceCount(getState(gameId).data?.faces) }),
            !builtin && mod.version && t('mods.version', { version: mod.version }),
            !builtin && mod.author && t('mods.by', { author: mod.author }),
            fileText,
            mod.autoMapped && t(mod.autoMapped === 1 ? 'mods.autoMappedOne' : 'mods.autoMapped', { count: mod.autoMapped }),
            !mod.enabled && t('mods.off')
        ].filter(Boolean).map(escapeHtml).join(' <i class="sep" aria-hidden="true"></i> ');
        const iconButton = (action, symbol, labelKey, disabled = false) => {
            const label = escapeHtml(t(labelKey));
            return `<button class="icon-btn content-pack-${action}" type="button" ${focus(action)} aria-label="${label}" title="${label}"${disabled ? ' disabled' : ''}>${icon(symbol)}</button>`;
        };
        // Files the game doesn't have: often new content on purpose, so one quiet line with every path
        // folded away and copied from there when a report needs them.
        const missing = mod.missingDestinations || [];
        const added = mod.missingDestinationCount || 0;
        const more = Math.max(0, added - missing.length);
        const adds = added ? '<details class="small faint mod-adds"><summary>' +
            escapeHtml(t(added === 1 ? 'mods.addsFilesOne' : 'mods.addsFiles', { count: added })) +
            '</summary><div class="mod-adds-list"><ul>' +
            missing.map(path => '<li>' + escapeHtml(path) + '</li>').join('') +
            (more > 0 ? '<li>' + escapeHtml(t('mods.missingDestinationMore', { count: more })) + '</li>' : '') +
            '</ul></div><div class="mod-adds-actions"><button type="button" class="btn btn-ghost mod-adds-copy">' +
            escapeHtml(t('mods.copyList')) + '</button></div><div>' + escapeHtml(t('mods.missingDestinationHint')) +
            '</div></details>' : '';
        const notices = [];
        if (mod.noOp && !added) notices.push(t('mods.noOp'));
        if (mod.enabled && mod.rosterWarning) notices.push(t(`mods.rosterWarning.${gameId}`));
        if (mod.editionReplacements) notices.push(t(mod.editionReplacements === 1 ? 'mods.editionReplacementsOne' : 'mods.editionReplacements',
            { count: mod.editionReplacements }));
        if (mod.editionMenus) notices.push(t(mod.editionMenus === 1 ? 'mods.editionMenusOne' : 'mods.editionMenus', { count: mod.editionMenus }));
        return `
            <div class="mod content-pack${mod.enabled ? '' : ' off'}" role="row" data-name="${escapeHtml(mod.name)}">
                <div class="mod-order" role="cell"><span>${index + 1}</span></div>
                <div role="cell" class="mod-info">
                    <button type="button" class="mod-name content-pack-open" ${focus('open')} title="${escapeHtml(mod.description || t('mods.openModFolder'))}" aria-label="${escapeHtml(t('mods.openNamed', { name: title }))}">${escapeHtml(title)}</button>
                    <div class="mod-meta">${details}</div>
                    ${mod.error ? '<div class="small error-text">' + escapeHtml(modError(mod)) + '</div>' : ''}
                    ${notices.map(notice => '<div class="small">' + escapeHtml(notice) + '</div>').join('')}
                    ${adds}
                </div>
                <div role="cell" class="mod-switch"><input type="checkbox" class="switch content-pack-enabled" role="switch" aria-label="${escapeHtml(t('mods.enableNamed', { name: title }))}" ${focus('enabled')}${mod.enabled ? ' checked' : ''}${mod.error && !mod.enabled ? ' disabled' : ''}></div>
                <div class="mod-move" role="cell">
                    ${iconButton('up', 'up', 'mods.moveUp', builtin || index === 0 || (index === 1 && firstBuiltin(gameId)))}
                    ${iconButton('down', 'down', 'mods.moveDown', builtin || index === count - 1)}
                </div>
                <div role="cell">${builtin ? '' : iconButton('remove', 'trash', 'mods.remove')}</div>
            </div>`;
    }

    // The built-in pack always stays first: nothing moves above it.
    function firstBuiltin(gameId) {
        return !!getState(gameId).data?.mods?.[0]?.builtin;
    }

    // Show 24: import faces from the recorded 1.21 update into the built-in pack.
    function facesHTML(gameId) {
        const faces = getState(gameId).data?.faces;
        if (!faces || (!faces.available && !faces.present)) return '';
        const job = faces.job || {};
        const button = (cls, key, kind = 'btn-secondary') =>
            `<button class="btn ${kind} ${cls}" type="button">${escapeHtml(t(key))}</button>`;
        const lines = [];
        let actions = '';
        let error = '';
        if (job.active) {
            lines.push(job.total ? t('mods.faces.progress', { copied: job.copied, total: job.total }) : t('mods.faces.starting'));
            actions = button('faces-cancel', 'mods.faces.cancel');
        } else {
            if (faces.present && !faces.broken && !faces.stale)
                lines.push(t('mods.faces.ready', { count: faceCount(faces), skipped: faces.skipped || 0 }));
            if (faces.present && faces.broken) lines.push(t('mods.faces.broken'));
            if (faces.present && !faces.broken && faces.stale) lines.push(t('mods.faces.stale'));
            if (!faces.present) lines.push(t('mods.faces.offer'), t('mods.faces.size'));
            if (job.finished && job.status === 'canceled') lines.push(t('mods.faces.canceled'));
            if (job.finished && job.status && !['complete', 'canceled'].includes(job.status))
            {
                const key = job.errorCode ? 'mods.faces.reasons.' + job.errorCode : '';
                const translated = key ? t(key, job.errorValues || {}) : '';
                error = (translated && translated !== key) ? translated
                    : job.reason ? t('mods.faces.failed', { reason: job.reason }) : t('mods.faces.failedPlain');
            }
            if (faces.available)
                actions += button('faces-import', faces.present ? 'mods.faces.rerun' : 'mods.faces.import', faces.present ? 'btn-secondary' : 'btn-primary');
            if (faces.present) actions += button('faces-remove', 'mods.faces.remove', 'btn-ghost');
        }
        if (faces.needsUpdate) lines.push(t('mods.faces.needsUpdate'));
        return `<section class="card faces-card" aria-label="${escapeHtml(t('mods.faces.title'))}">
            <h3>${escapeHtml(t('mods.faces.title'))}</h3>
            ${lines.map(line => '<p class="small">' + escapeHtml(line) + '</p>').join('')}
            ${error ? '<p class="small error-text" role="alert">' + escapeHtml(error) + '</p>' : ''}
            <p class="small faint">${escapeHtml(t('mods.faces.note'))}</p>
            ${actions ? '<div class="actions">' + actions + '</div>' : ''}
        </section>`;
    }

    async function startFaces(gameId) {
        try {
            const result = await run('start-face-import', { game: backendId(gameId) });
            if (!result || !result.success) {
                const key = result?.errorCode ? 'mods.faces.reasons.' + result.errorCode : '';
                const translated = key ? t(key) : '';
                throw new Error((translated && translated !== key) ? translated
                    : (result && result.error) || t('mods.faces.failedPlain'));
            }
        } catch (error) {
            reportError(error);
        }
        return pollFaces(gameId);
    }

    async function cancelFaces(gameId) {
        try {
            await run('cancel-face-import', { game: backendId(gameId) });
        } catch (error) {
            reportError(error);
        }
    }

    async function removeFaces(gameId) {
        const choice = await window.showMessageBox(t('mods.faces.removeTitle'), t('mods.faces.removeBody'),
            [{ label: t('common.cancel'), cancel: true }, { label: t('mods.faces.remove'), danger: true }]);
        if (choice !== 1) return;
        try {
            const result = await run('remove-face-import', { game: backendId(gameId) });
            if (!result || !result.success) throw new Error((result && result.error) || t('mods.faces.removeFailed'));
            window.showToast(t('mods.faces.removed'), 'success');
        } catch (error) {
            reportError(error);
        }
        load(gameId);
    }

    // Refresh the page while an import runs; one poller per game.
    async function pollFaces(gameId) {
        const s = getState(gameId);
        if (s.facesPolling) return;
        s.facesPolling = true;
        try {
            for (;;) {
                await load(gameId);
                if (!s.data?.faces?.job?.active || !panel(gameId)) break;
                await new Promise(resolve => setTimeout(resolve, 500));
            }
            const job = s.data?.faces?.job;
            if (job?.finished && job.status === 'complete') window.showToast(t('mods.faces.done'), 'success');
        } finally {
            s.facesPolling = false;
        }
    }

    function entryButtons() {
        return `
            <button class="btn btn-primary content-packs-add-zip" type="button">${icon('plus')}${escapeHtml(t('mods.addZip'))}</button>
            <button class="btn btn-secondary content-packs-add-folder" type="button">${escapeHtml(t('mods.addFolder'))}</button>`;
    }

    // What a ZIP password does and does not protect, under the Add buttons' list.
    function zipNote() {
        return '<p class="small faint mods-zip-note">' + escapeHtml([t('mods.password.pageNote'),
            t('mods.password.storedNote'), t('mods.password.namesNote')].join(' ')) + '</p>';
    }

    function openButton(withIcon) {
        return `<button class="btn btn-ghost content-packs-open" type="button">${withIcon ? icon('folder') : ''}${escapeHtml(t('mods.openFolder'))}</button>`;
    }

    function rosterRow(save, data) {
        const name = escapeHtml(save.name);
        const focusName = name + (data.singleActive && !save.active ? '-inactive' : '');
        const date = save.mtime ? new Date(save.mtime * 1000).toLocaleDateString(
            window.LauncherI18n?.getLanguage(), { year: 'numeric', month: 'short', day: 'numeric' }) : '';
        const button = (action, key) => '<button type="button" class="btn btn-ghost roster-' + action +
            '" data-roster-action="' + action + '" data-focus="roster-' + focusName + '-' + action + '">' + escapeHtml(t(key)) + '</button>';
        const info = [save.incomplete ? t('rosters.incomplete') : '',
            data.singleActive ? t(save.active ? 'rosters.active' : 'rosters.inactive') : '', date, formatSize(save.size)];
        return '<li class="roster-row" data-roster-name="' + name + '" data-roster-inactive="' + (data.singleActive && !save.active) + '">' +
            '<div class="mod-info"><strong>' + escapeHtml(save.title) + '</strong>' +
            '<div class="mod-meta">' + escapeHtml(info.filter(Boolean).join(' · ')) + '</div></div>' +
            '<div class="actions" role="group" aria-label="' + escapeHtml(save.title) + '">' +
            (save.incomplete ? '' : button('open', 'rosters.openFolder') + button('export', 'rosters.export')) +
            (data.singleActive && !save.incomplete && (!save.active || data.multipleActive) ? button('activate', 'rosters.makeActive') : '') +
            (data.singleActive && save.active && !save.incomplete ? button('park', 'rosters.park') : '') +
            button('remove', 'mods.remove') + '</div></li>';
    }

    function renderRosters(gameId) {
        const area = panel(gameId)?.querySelector('.roster-area');
        if (!area) return;
        const s = getState(gameId);
        const data = s.data?.rosterSaves;
        if (!data) {
            area.textContent = '';
            return;
        }
        const focused = area.contains(document.activeElement) ? document.activeElement.dataset.focus : '';
        const ready = data.installed ?? s.data.installed;
        const status = s.rosterStatus;
        area.innerHTML = '<section class="roster-saves" aria-label="' + escapeHtml(t('rosters.title')) + '">' +
            '<div class="roster-heading"><h2>' + escapeHtml(t('rosters.title')) + '</h2>' +
            (ready ? '<button class="btn btn-secondary roster-install" type="button" data-focus="roster-install">' +
                icon('plus') + escapeHtml(t('rosters.install')) + '</button>' : '') + '</div>' +
            '<p>' + escapeHtml(t('rosters.about')) + '</p>' +
            '<p class="small">' + escapeHtml(t('rosters.load')) + ' ' + escapeHtml(t('rosters.reload')) +
            (data.singleActive ? '' : ' ' + escapeHtml(t('rosters.refresh')) + ' ' + escapeHtml(t('rosters.confirm'))) +
            ' ' + escapeHtml(t('rosters.live')) + ' ' + escapeHtml(t(data.singleActive ? 'rosters.loadActive' : 'rosters.pick')) + '</p>' +
            (data.multipleActive ? '<p class="small">' + escapeHtml(t('rosters.multiple')) + '</p>' : '') +
            (data.error ? '<p class="small error-text">' + escapeHtml(rosterError(data.error)) + '</p>' +
                (rosterJournal(data.error)?.restore ? '<button type="button" class="btn btn-secondary roster-restore"' +
                    ' data-focus="roster-restore">' + escapeHtml(t('rosters.restoreBackup')) + '</button>' : '') : '') +
            (data.notice ? '<p class="small roster-notice">' + escapeHtml(rosterError(data.notice)) + '</p>' : '') +
            '<div class="status-line roster-status' + (status?.error ? ' error-text' : '') + '" role="status"' +
            (status ? '>' + escapeHtml(status.messages.map(([key, vars]) => t(key, vars)).join(' ')) : ' hidden>') + '</div>' +
            (data.saves.length ? '<ul class="roster-list">' + data.saves.map(save => rosterRow(save, data)).join('') + '</ul>' :
                '<p class="small">' + escapeHtml(t(ready ? 'rosters.empty' : 'mods.setUpFirst')) + '</p>') + '</section>';
        if (focused) {
            const control = Array.from(area.querySelectorAll('[data-focus]')).find(el => el.dataset.focus === focused);
            (control || area.querySelector('.roster-install'))?.focus();
        }
    }

    // A refused orphan recovery names its journal, its backup and any pending publish record:
    // journal[-restore]:<journal>|<backup>[|<publish>].
    function rosterJournal(code) {
        const match = /^(journal|journal-restore):([^|]*)\|([^|]*)(?:\|(.*))?$/s.exec(String(code ?? ''));
        return match ? {
            journal: match[2], backup: match[3], publish: match[4] || '',
            restore: match[1] === 'journal-restore' && !!match[3] && !match[4]
        } : null;
    }

    function rosterErrorMessage(code) {
        const journal = rosterJournal(code);
        if (journal) {
            const key = !journal.backup ? 'journalDamaged' : journal.restore ? 'journalRestore' :
                journal.publish ? 'journalPublish' : 'journal';
            return ['rosters.errors.' + key, { journal: journal.journal, backup: journal.backup, publish: journal.publish }];
        }
        const separator = String(code).indexOf(':');
        if (separator > 0) {
            const kind = code.slice(0, separator);
            if (['unexpected', 'size', 'missing-param'].includes(kind))
                return ['rosters.errors.' + kind, { name: code.slice(separator + 1) }];
            if (kind === 'backup-kept') return ['rosters.backupKept', { path: code.slice(separator + 1) }];
        }
        const key = 'rosters.errors.' + code;
        return [t(key) === key ? 'rosters.errors.failed' : key];
    }

    function rosterError(code) {
        return t(...rosterErrorMessage(code));
    }

    function rosterStatus(gameId, messages, error = false) {
        getState(gameId).rosterStatus = messages ? { messages, error } : null;
        renderRosters(gameId);
    }

    async function rosterJob(command, payload) {
        let result = await run(command, payload);
        while (result?.pending) {
            const id = result.pending;
            await new Promise(resolve => setTimeout(resolve, 150));
            result = await run('get-roster-job', { game: payload.game, id });
        }
        return result;
    }

    async function installRoster(gameId) {
        const choice = await window.showMessageBox(t('rosters.install'), t('rosters.chooseSource'),
            [{ label: t('common.cancel'), cancel: true }, t('rosters.zip'), t('rosters.folder')]);
        if (choice !== 1 && choice !== 2) return;
        const kind = choice === 1 ? 'zip' : 'folder';
        const path = kind === 'zip'
            ? await run('browse-file', { title: t('rosters.install'), filters: [{ name: t('mods.zipFilter'), pattern: '*.zip' }] })
            : await run('browse-folder', {});
        if (!path) return;
        const payload = { game: gameId, kind, path };
        for (;;) {
            rosterStatus(gameId, [['rosters.installing']]);
            const result = await rosterJob('install-roster-save', payload);
            if (!result || result.error) {
                rosterStatus(gameId, [rosterErrorMessage(result?.error)], true);
                // Refresh the listing so a refused recovery can offer its way out.
                if (rosterJournal(result?.error)) await load(gameId);
                return;
            }
            if (result.needsChoice) {
                const choice = await window.showMessageBox(t('rosters.install'), t('rosters.activeOffer'),
                    [{ label: t('common.cancel'), cancel: true }, t('rosters.activateNew'), t('rosters.keepActive')]);
                if (choice !== 1 && choice !== 2) return rosterStatus(gameId, null);
                payload.activation = choice === 1 ? 'active' : 'inactive';
                continue;
            }
            if (!result.clashes?.length) {
                const skipped = result.skipped || [];
                const messages = [['rosters.summary', { installed: result.installed, renamed: result.renamed, skipped: skipped.length }]];
                if (result.normalized) messages.push(['rosters.normalized', { count: result.normalized }]);
                for (const item of skipped) messages.push(['rosters.skipReason', { name: item.name, reason: rosterError(item.reason) }]);
                rosterStatus(gameId, messages, skipped.length > 0);
                return load(gameId);
            }
            rosterStatus(gameId, null);
            const names = result.clashes.slice(0, 5).join(', ');
            const more = result.clashes.length > 5 ? ' ' + t('rosters.more', { count: result.clashes.length - 5 }) : '';
            const copy = await window.showMessageBox(t('rosters.clash'), t('rosters.clashBody', { names: names + more }),
                [{ label: t('common.cancel'), cancel: true }, t('rosters.copy')]);
            if (copy !== 1) return;
            payload.approvedClashes = result.clashes;
        }
    }

    // Confirmed, then acts only on the journal named in the confirmation.
    async function restoreRoster(gameId) {
        const data = getState(gameId).data?.rosterSaves;
        const journal = rosterJournal(data?.error);
        if (!journal?.restore) return;
        if (data.running) return rosterStatus(gameId, [['rosters.errors.playing']], true);
        const choice = await window.showMessageBox(t('rosters.restoreTitle'),
            t('rosters.restoreBody', { journal: journal.journal, backup: journal.backup }),
            [{ label: t('common.cancel'), cancel: true }, t('rosters.restoreBackup')]);
        if (choice !== 1) return;
        const result = await rosterJob('restore-roster-backup', { game: gameId, journal: journal.journal });
        if (result?.success) rosterStatus(gameId, [['rosters.restored']]);
        else rosterStatus(gameId, [rosterErrorMessage(result?.error)], true);
        await load(gameId);
    }

    async function rosterClick(gameId, event) {
        const s = getState(gameId);
        if (s.rosterBusy) return;
        const control = event.target.closest('[data-roster-action]');
        const install = event.target.closest('.roster-install');
        const restore = event.target.closest('.roster-restore');
        if (!control && !install && !restore) return;
        const name = control?.closest('[data-roster-name]').dataset.rosterName;
        const payload = { game: gameId, name };
        if (s.data?.rosterSaves?.singleActive) payload.inactive = control?.closest('[data-roster-name]').dataset.rosterInactive === 'true';
        s.rosterBusy = true;
        try {
            if (install) return await installRoster(gameId);
            if (restore) return await restoreRoster(gameId);
            switch (control.dataset.rosterAction) {
                case 'open': {
                    const result = await run('open-roster-folder', payload);
                    if (!result?.success) rosterStatus(gameId, [rosterErrorMessage(result?.error)], true);
                    break;
                }
                case 'export': {
                    const selected = await run('browse-roster-export', {
                        ...payload, title: t('rosters.export'), filter: t('mods.zipFilter')
                    });
                    if (!selected?.success) return rosterStatus(gameId, [rosterErrorMessage(selected?.error)], true);
                    if (!selected.path) return;
                    rosterStatus(gameId, [['rosters.exporting']]);
                    const result = await rosterJob('export-roster-save', { ...payload, path: selected.path });
                    if (result?.success) rosterStatus(gameId, [['rosters.exported']]);
                    else rosterStatus(gameId, [rosterErrorMessage(result?.error)], true);
                    break;
                }
                case 'activate':
                case 'park': {
                    if (s.data.rosterSaves.running) return rosterStatus(gameId, [['rosters.errors.playing']], true);
                    const result = await rosterJob(control.dataset.rosterAction === 'activate' ? 'make-roster-active' : 'park-roster-save', payload);
                    if (!result?.success) rosterStatus(gameId, [rosterErrorMessage(result?.error)], true);
                    else rosterStatus(gameId, null);
                    await load(gameId);
                    break;
                }
                case 'remove': {
                    if (s.data.rosterSaves.running) return rosterStatus(gameId, [['rosters.errors.playing']], true);
                    const title = s.data.rosterSaves.saves.find(save => save.name === name &&
                        (!s.data.rosterSaves.singleActive || !save.active === payload.inactive))?.title || name;
                    const choice = await window.showMessageBox(t('rosters.removeTitle'), t('rosters.removeBody', { title }),
                        [{ label: t('common.cancel'), cancel: true }, { label: t('mods.remove'), danger: true }]);
                    if (choice !== 1) return;
                    const result = await rosterJob('remove-roster-save', payload);
                    if (result?.success) rosterStatus(gameId, [['rosters.removed', { title }]]);
                    else rosterStatus(gameId, [rosterErrorMessage(result?.error)], true);
                    await load(gameId);
                    break;
                }
            }
        } catch {
            rosterStatus(gameId, [['rosters.errors.failed']], true);
        } finally {
            s.rosterBusy = false;
        }
    }

    function render(gameId) {
        const host = panel(gameId);
        if (!host) return;
        const s = getState(gameId);
        if (!host.querySelector('.content-packs-body')) {
            host.innerHTML = '<div class="status-line content-packs-status" role="status" hidden></div>' +
                '<div class="content-packs-body">' + escapeHtml(t('mods.loading')) + '</div><div class="roster-area"></div>';
            host.querySelector('.roster-area').addEventListener('click', event => rosterClick(gameId, event));
            const body = host.querySelector('.content-packs-body');
            body.addEventListener('click', event => {
                const target = event.target;
                if (target.closest('.content-packs-add-zip')) return addMod(gameId, 'zip');
                if (target.closest('.content-packs-add-folder')) return addMod(gameId, 'folder');
                if (target.closest('.content-packs-open')) return openFolder(gameId);
                if (target.closest('.content-packs-refresh')) return load(gameId);
                if (target.closest('.faces-import')) return startFaces(gameId);
                if (target.closest('.faces-cancel')) return cancelFaces(gameId);
                if (target.closest('.faces-remove')) return removeFaces(gameId);
                return onListClick(gameId, event);
            });
            body.addEventListener('change', event => onListChange(gameId, event));
        }
        if (s.importing) showStatus(gameId, installingText(s));
        return load(gameId);
    }

    function showStatus(gameId, text, kind) {
        const status = panel(gameId)?.querySelector('.content-packs-status');
        if (!status) return;
        status.hidden = !text;
        status.textContent = text || '';
        status.className = 'status-line content-packs-status' + (kind === 'error' ? ' error-text' : '');
    }

    async function load(gameId) {
        const s = getState(gameId);
        const request = ++s.request;
        try {
            const data = await run('get-mods', { game: backendId(gameId) });
            if (request !== s.request) return;
            s.data = data;
        } catch (error) {
            reportError(error);
            return;
        }
        renderList(gameId);
        // A face import started earlier (or from another visit) keeps the page current.
        if (s.data?.faces?.job?.active && !s.facesPolling) pollFaces(gameId);
    }

    function renderList(gameId) {
        const host = panel(gameId);
        const body = host?.querySelector('.content-packs-body');
        if (!body) return;
        renderRosters(gameId);
        const data = getState(gameId).data;
        const mods = data?.mods || [];
        const needsUpdate = data?.installed && !data.supported;
        const updateNotice = needsUpdate
            ? '<p class="status-line" role="status">' + escapeHtml(t('mods.needsUpdate')) + '</p>' : '';
        const count = document.getElementById('mods-count');
        if (count) {
            count.textContent = String(mods.length);
            count.hidden = !mods.length;
        }
        body.hidden = data?.modPacks === false;
        if (body.hidden) return;

        if (!data?.installed || !mods.length) {
            const art = '<svg class="empty-art" viewBox="0 0 88 88" aria-hidden="true">' +
                '<path d="M44 9 77 42 44 75 11 42Z" fill="none" stroke="currentColor" stroke-width="2" stroke-dasharray="5 5"/>' +
                '<path d="m44 3 10 10-10 10L34 13zm33 29 10 10-10 10-10-10zm-66 0 10 10-10 10L1 42Z" fill="var(--surface-3)" stroke="currentColor" stroke-width="2" stroke-linejoin="round"/>' +
                '<circle cx="44" cy="42" r="12" fill="var(--accent)"/><path d="M44 36v12m-6-6h12" stroke="var(--accent-ink)" stroke-width="3" stroke-linecap="round"/></svg>';
            body.classList.add('is-empty');
            body.innerHTML = `${updateNotice}${facesHTML(gameId)}<div class="empty">
                ${art}<h2>${escapeHtml(t('mods.emptyTitle'))}</h2>
                <p>${escapeHtml(t(data?.installed ? 'mods.empty' : 'mods.setUpFirst'))}</p>
                ${data?.installed ? '<div class="actions">' + entryButtons() + openButton(false) + '</div>' + zipNote() : ''}
            </div>`;
            return;
        }

        body.classList.remove('is-empty');
        const refreshLabel = escapeHtml(t('mods.refreshHint'));
        body.innerHTML = `
            ${updateNotice}
            ${facesHTML(gameId)}
            <div class="mods-toolbar spread">
                <div class="actions">${entryButtons()}</div>
                <div class="actions">${openButton(true)}
                    <button type="button" class="icon-btn content-packs-refresh" aria-label="${refreshLabel}" title="${refreshLabel}">${icon('refresh')}</button>
                </div>
            </div>
            <div class="mods" role="table" aria-label="${escapeHtml(t('game.mods'))}">
                <div class="mods-head" role="row">
                    <span role="columnheader">#</span><span role="columnheader">${escapeHtml(t('mods.columnMod'))}</span>
                    <span role="columnheader">${escapeHtml(t('mods.columnOn'))}</span>
                    <span role="columnheader">${escapeHtml(t('mods.columnOrder'))}</span><span role="columnheader" aria-label="${escapeHtml(t('mods.remove'))}"></span>
                </div>
                ${mods.map((mod, i) => rowHTML(gameId, mod, i, mods.length)).join('')}
            </div>
            ${needsUpdate ? '' : '<p class="small faint mods-note">' + escapeHtml(t('mods.orderNote')) + '</p>'}
            ${zipNote()}`;
    }

    async function onListChange(gameId, event) {
        const checkbox = event.target.closest('.content-pack-enabled');
        if (!checkbox) return;
        const name = checkbox.closest('.content-pack').dataset.name;
        try {
            const result = await run('set-mod-enabled', { game: backendId(gameId), name, enabled: checkbox.checked });
            if (!result || !result.success) throw new Error((result && result.error) || t('mods.saveFailed'));
        } catch (error) {
            reportError(error);
        }
        load(gameId);
    }

    async function onListClick(gameId, event) {
        const row = event.target.closest('.content-pack');
        if (!row) return;
        const name = row.dataset.name;

        if (event.target.closest('.content-pack-up')) return move(gameId, name, -1);
        if (event.target.closest('.content-pack-down')) return move(gameId, name, 1);
        if (event.target.closest('.mod-adds-copy')) return copyMissing(gameId, name);
        if (event.target.closest('.content-pack-open')) {
            return run('open-folder', { game: backendId(gameId), name }).catch(reportError);
        }
        if (event.target.closest('.content-pack-remove')) return remove(gameId, name);
    }

    async function move(gameId, name, delta) {
        const data = getState(gameId).data;
        const names = (data.mods || []).map(mod => mod.name);
        const from = names.indexOf(name);
        const to = from + delta;
        if (from < 0 || to < 0 || to >= names.length) return;
        names.splice(to, 0, names.splice(from, 1)[0]);
        try {
            const result = await run('set-mod-order', { game: backendId(gameId), names });
            if (!result || !result.success) throw new Error((result && result.error) || t('mods.saveFailed'));
        } catch (error) {
            reportError(error);
        }
        load(gameId);
    }

    async function remove(gameId, name) {
        const choice = await window.showMessageBox(t('mods.removeTitle'), t('mods.removeBody', { name }), [{ label: t('common.cancel'), cancel: true }, { label: t('mods.remove'), danger: true }]);
        if (choice !== 1) return;
        try {
            const result = await run('uninstall-mod', { game: backendId(gameId), name });
            if (!result || !result.success) throw new Error((result && result.error) || t('mods.removeFailed'));
            window.showToast(t('mods.removed', { name }), 'success');
        } catch (error) {
            reportError(error);
        }
        load(gameId);
    }

    // Copies every path the pack adds, one per line, as the Mods page lists them.
    async function copyMissing(gameId, name) {
        const mod = (getState(gameId).data?.mods || []).find(item => item.name === name);
        const paths = (mod && mod.missingDestinations) || [];
        if (!paths.length) return;
        try {
            const answer = await run('copy-to-clipboard', { text: paths.join('\n') });
            window.showToast(t(answer?.success ? 'mods.copyListDone' : 'support.copyFailed'),
                answer?.success ? 'success' : 'error');
        } catch (error) {
            reportError(error);
        }
    }

    async function openFolder(gameId) {
        const data = getState(gameId).data;
        if (!data || !data.folder) return;
        try {
            const prepared = await run('prepare-mods-folder', { game: backendId(gameId) });
            if (!prepared?.success) throw new Error(prepared?.error || t('mods.saveFailed'));
            await run('open-folder', { game: backendId(gameId) });
        } catch (error) {
            reportError(error);
        }
    }

    // A translated message for a backend error: mods.errors.<errorCode> with its values, else
    // the backend's own text.
    // The Korean translation is for Korean players, and the launcher has no Korean: its messages carry a
    // second line in Korean, whatever the language.
    const KOREAN = {
        making: '한글 모드를 만드는 중입니다… {{percent}}%',
        made: '한글 모드가 설치되고 켜졌습니다. 이 모드에는 게임 파일 일부가 들어 있으니 공유하지 마시고, 대신 커뮤니티의 ZIP 파일을 공유해 주세요.',
        koreanGameFile: '게임 파일이 원본이 아니어서 한글 모드를 만들 수 없습니다. 게임 설정(Set up)에서 패치하지 않은 원본 게임 폴더를 선택해 주세요.',
        koreanGameFolder: '게임 폴더를 찾을 수 없습니다. 게임 설정(Set up)에서 원본 게임 폴더를 다시 선택해 주세요.',
        koreanSpace: '디스크 공간이 부족합니다. 런처가 있는 드라이브에 약 {{size}}가 필요합니다.',
        koreanZip: 'ZIP 파일이 손상되었거나 변경되었습니다. 한글 패치를 다시 내려받아 주세요.',
        koreanVersion: '이 버전의 한글 패치는 지원하지 않습니다. 통합 한글패치 066의 원본 ZIP 파일을 선택해 주세요.',
        koreanInstalled: '한글 모드가 이미 목록에 있습니다({{name}}). 다시 만들려면 먼저 삭제해 주세요.',
        koreanNeedsPackage: '현재 설치된 Show 26 패키지에는 이 기능이 없습니다. MLB The Show 26 > Settings > Updates에서 Beta를 선택하고 업데이트해 주세요.',
        koreanFailed: '한글 모드를 만들지 못했습니다. Support 페이지에서 로그를 저장해 문의해 주세요.'
    };

    function withKorean(text, key, values = {}) {
        return KOREAN[key] ? text + '\n' + KOREAN[key].replace(/\{\{(\w+)\}\}/g, (_, name) => values[name] ?? '') : text;
    }

    function modError(source) {
        const code = source && source.errorCode;
        if (code) {
            const key = 'mods.errors.' + code;
            const values = { ...source.errorValues };
            if (values.bytes) values.size = formatSize(Number(values.bytes));
            const text = t(key, values);
            if (text !== key) return withKorean(text, code, values);
        }
        return (source && source.error) || t('mods.installFailed');
    }

    // Asks for a ZIP password in a masked field. Resolves with the text, or null on Cancel. The
    // field is emptied as soon as the dialog closes.
    function askPassword(name, wrong) {
        const dialog = document.getElementById('zip-password-dialog');
        if (!dialog) return Promise.resolve(null);
        const $ = id => document.getElementById(id);
        const input = $('zip-password');
        const error = $('zip-password-error');
        const opener = document.activeElement;
        $('zip-password-title').textContent = t('mods.password.title');
        $('zip-password-intro').textContent = t('mods.password.intro', { name });
        $('zip-password-label').textContent = t('mods.password.label');
        $('zip-password-stored').textContent = t('mods.password.storedNote');
        $('zip-password-names').textContent = t('mods.password.namesNote');
        $('zip-password-cancel').textContent = t('common.cancel');
        $('zip-password-submit').textContent = t('mods.password.install');
        const showError = key => {
            error.textContent = key ? t(key) : '';
            error.hidden = !key;
        };
        showError(wrong ? 'mods.password.wrong' : '');
        input.value = '';
        dialog.hidden = false;
        dialog.removeAttribute('inert');
        input.focus();
        return new Promise(resolve => {
            const finish = value => {
                $('zip-password-submit').removeEventListener('click', submit);
                $('zip-password-cancel').removeEventListener('click', cancel);
                input.removeEventListener('keydown', keys);
                input.value = '';
                showError('');
                dialog.hidden = true;
                dialog.setAttribute('inert', '');
                if (opener && opener.isConnected && typeof opener.focus === 'function') opener.focus();
                resolve(value);
            };
            const submit = () => {
                if (!input.value) {
                    showError('mods.password.required');
                    input.focus();
                    return;
                }
                finish(input.value);
            };
            const cancel = () => finish(null);
            const keys = event => {
                if (event.key === 'Enter') {
                    event.preventDefault();
                    submit();
                } else if (event.key === 'Escape') {
                    event.preventDefault();
                    cancel();
                }
            };
            $('zip-password-submit').addEventListener('click', submit);
            $('zip-password-cancel').addEventListener('click', cancel);
            input.addEventListener('keydown', keys);
        });
    }

    async function addMod(gameId, kind) {
        const s = getState(gameId);
        if (s.importing) return;

        let source = null;
        try {
            source = kind === 'zip'
                ? await run('browse-file', { title: t('mods.pickZip'), filters: [{ name: t('mods.zipFilter'), pattern: '*.zip' }] })
                : await run('browse-folder', {});
        } catch (error) {
            reportError(error);
            return;
        }
        if (!source) return;

        const label = source.split(/[\\/]/).pop();
        let password = null;
        for (;;) {
            const payload = { game: backendId(gameId), path: source, kind };
            if (password !== null) payload.password = password;
            password = null;
            try {
                const started = await run('import-mod', payload);
                delete payload.password;
                if (!started || !started.success) throw new Error(modError(started));
            } catch (error) {
                delete payload.password;
                reportError(error);
                return;
            }

            s.importing = label;
            s.imported = null;
            showStatus(gameId, t('mods.installing', { name: label }));
            const job = await waitForImport(gameId);
            const korean = job && Number.isInteger(job.koreanPercent);
            s.importing = null;
            // An encrypted ZIP: ask for the password, again after a wrong one; Cancel stops.
            if (job && (job.errorCode === 'passwordRequired' || job.errorCode === 'wrongPassword')) {
                showStatus(gameId, '');
                password = await askPassword(label, job.errorCode === 'wrongPassword');
                if (password === null) return load(gameId);
                continue;
            }
            if (job && (job.error || job.errorCode)) {
                showStatus(gameId, modError(job), 'error');
            } else {
                showStatus(gameId, korean ? withKorean(t('mods.koreanMade'), 'made') : '');
                window.showToast(t('mods.installed', { name: (job && job.name) || '' }), 'success');
            }
            return load(gameId);
        }
    }

    // Small packs are done before anybody can read a number.
    const COUNTED_FROM = 64 * 1024 * 1024;

    function installingText(s) {
        const { done, total } = s.imported || {};
        if (!(total >= COUNTED_FROM)) return t('mods.installing', { name: s.importing });
        return t('mods.installingSize', { name: s.importing, done: formatSize(done), total: formatSize(total),
            percent: Math.floor(done * 100 / total) });
    }

    async function waitForImport(gameId) {
        for (;;) {
            let job = null;
            try {
                job = await run('get-mod-import', { game: backendId(gameId) });
            } catch (error) {
                return { active: false, finished: true, error: String(error.message || error) };
            }
            if (!job || !job.active) return job;
            if (Number.isInteger(job.koreanPercent)) {
                const values = { percent: job.koreanPercent };
                showStatus(gameId, withKorean(t('mods.koreanMaking', values), 'making', values));
            } else if (job.total) {
                const s = getState(gameId);
                s.imported = { done: job.done, total: job.total };
                showStatus(gameId, installingText(s));
            }
            await new Promise(resolve => setTimeout(resolve, 300));
        }
    }

    window.ModsView = {
        render
    };
})();
