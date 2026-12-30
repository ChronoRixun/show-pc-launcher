const assert = require('node:assert/strict');
const { page, test } = require('./harness');
const fs = require('node:fs');
const path = require('node:path');

const show23 = {
    key: 'show23', displayName: 'MLB The Show 23', titleId: 'CUSA35521', state: 'setUp',
    art: { card: 'show23-card.png', banner: 'show23-banner.png' },
    features: { cardImport: true, mods: true, unlockAllCards: true, removeCopy: true, versions: true, matchData: true },
    commands: {
        status: 'get-show23', setup: 'setup-show23', setupStatus: 'get-setup-inputs', cancelSetup: 'cancel-setup',
        play: 'play-show23', playStatus: 'get-play', stopPlay: 'stop-play', verify: 'verify-show23',
        verifyStatus: 'get-verify', repair: 'repair-runtime', changeRuntime: 'change-runtime', runtimeStatus: 'get-runtime-repair'
    }
};
const fixture = { ...show23, key: 'fixture', displayName: 'Fixture', features: { ...show23.features, versions: false } };
const channel = extra => ({ game: 'show23', setting: '', channel: 'stable', installed: '0.2.9', bundled: '0.2.9',
    phase: 'idle', busy: false, latest: '', missing: 0, done: 0, total: 0, error: '', checkedAt: 0, ...extra });

function open(replies = {}, { modal = false } = {}) {
    const requests = [];
    const backend = {
        'get-settings': { playerName: 'Player', language: 'en', offline: false, channel: 'stable' },
        'get-launcher-update': { enabled: false },
        'get-games': [show23, fixture],
        'get-show23': { ready: true, setUp: true, version: '1.00', folder: 'Q:\\Fixture\\Show23' },
        'get-fixture': { ready: true, setUp: true, version: '1.00', folder: 'Q:\\Fixture\\fixture-install' },
        'get-play': { phase: 'idle' },
        'get-fixture-play': { phase: 'idle' },
        'get-game-channel': channel(),
        ...replies
    };
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/mods-view.js', 'app/launcher-update.js',
                  'app/game-channel-view.js', 'app/main.js', ...(modal ? ['ui/message-box.js'] : [])],
        backend: { handle(command, payload) {
            requests.push({ command, payload });
            const reply = backend[command];
            return typeof reply === 'function' ? reply(payload, requests) : (reply ?? null);
        } }
    });
    const id = name => view.document.getElementById(name);
    const sent = command => requests.filter(item => item.command === command);
    return { ...view, id, sent, backend };
}

test('game channel: the games with runtime channels each have one update group, showing the installed runtime', async () => {
    const view = open();
    await view.clock.advance(0);
    const rows = view.id('game-channels').querySelectorAll('[data-game-group]');
    assert.deepEqual(rows.map(row => row.dataset.gameGroup), ['show23'], 'only games whose runtime is versioned');
    assert.equal(view.id('game-channel-version-show23').textContent, 'Engine and server 0.2.9');
    assert.equal(view.id('game-channel-status-show23').textContent, 'Not checked yet');
    assert.equal(view.id('game-channel-show23').value, '');
    assert.match(view.id('game-channel-show23').querySelectorAll('option')[0].textContent, /Same as the launcher \(Stable\)/);
    assert.equal(view.id('game-channel-download-show23').hidden, true);
    assert.equal(view.sent('get-game-channel').at(-1).payload.game, 'show23');
});

test('game channel: download percent, speed and remaining time use the selected language', async () => {
    const view = open({
        'get-game-channel': channel({ phase: 'downloading', latest: '0.3.1', done: 2e6, total: 10e6, speed: 1e6 })
    });
    await view.clock.advance(0);
    const status = view.id('game-channel-status-show23');
    assert.match(status.textContent, /20% · 1 MB\/s · 8 sec left/);
    const i18n = view.window.LauncherI18n;
    for (const [locale, match] of [['fr', /encore/], ['es', /quedan/], ['ru', /осталось/]]) {
        i18n.setLanguage(locale);
        assert.match(i18n.downloadProgress('20%', { done: 2e6, total: 10e6, speed: 1e6 }), match);
    }
    assert.equal(i18n.downloadProgress('20%', { done: 2e6, total: 10e6, speed: 0 }), '20%');
});

test('game channel: Show 20 has its own row and offers the cached set for offline setup', async () => {
    const show20 = {
        key: 'show20', displayName: 'MLB The Show 20',
        features: { runtimeChannel: true }, commands: { status: 'get-show20' }
    };
    const view = open({
        'get-settings': { offline: true, channel: 'stable' },
        'get-games': [show20, show23],
        'get-game-channel': ({ game }) => game === 'show20'
            ? channel({ game, installed: '', bundled: '', cached: '0.1.0', phase: 'offline' })
            : channel()
    });
    await view.clock.advance(0);
    assert.deepEqual(view.id('game-channels').querySelectorAll('[data-game-group]').map(row => row.dataset.gameGroup),
        ['show20', 'show23']);
    assert.equal(view.id('game-channel-status-show20').textContent, '0.1.0 is available offline. Set up the game to use it.');
    assert.equal(view.id('game-channel-download-show20').hidden, true);
});

test('game channel: Check for updates asks the game channel, offers the download and refreshes the tile after it', async () => {
    let phase = 'idle';
    const view = open({
        'check-game-channel': () => { phase = 'available'; return true; },
        'download-game-channel': () => { phase = 'downloading'; return true; },
        'get-game-channel': () => {
            if (phase === 'downloading') {
                phase = 'ready';
                return channel({ phase: 'downloading', busy: true, latest: '0.2.10', done: 512, total: 1024 });
            }
            return channel({ phase, latest: phase === 'idle' ? '' : '0.2.10', missing: 3 * 1024 * 1024 });
        }
    });
    await view.clock.advance(0);
    view.id('check-parts').click();
    await view.clock.advance(0);
    assert.equal(view.sent('check-game-channel').at(-1).payload.game, 'show23');
    assert.match(view.id('game-channel-status-show23').textContent, /0\.2\.10 is available \(3\.0 MB to download\)/);
    const download = view.id('game-channel-download-show23');
    assert.equal(download.hidden, false);
    assert.equal(download.textContent, 'Download 0.2.10');
    const statusReads = view.sent('get-show23').length;
    download.click();
    await view.clock.advance(1000);
    assert.equal(JSON.stringify(view.sent('download-game-channel').at(-1).payload), JSON.stringify({ game: 'show23', version: '0.2.10' }));
    assert.match(view.id('game-channel-status-show23').textContent, /0\.2\.10 is downloaded\. Choose Update engine and server/);
    assert.equal(view.id('game-channel-download-show23').hidden, true);
    assert.ok(view.sent('get-show23').length > statusReads, 'the tile reads its status again and can offer the update');
});

test('game channel: the channel choice is saved per game and a refused download says why', async () => {
    const view = open({
        'set-game-channel': () => true,
        'get-game-channel': () => channel({ phase: 'available', latest: '0.2.10-beta.1', missing: 2048 }),
        'download-game-channel': () => false
    });
    await view.clock.advance(0);
    const select = view.id('game-channel-show23');
    select.value = 'beta';
    select.dispatchEvent(new view.window.Event('change'));
    await view.clock.advance(0);
    assert.equal(JSON.stringify(view.sent('set-game-channel').at(-1).payload), JSON.stringify({ game: 'show23', channel: 'beta' }));
    view.id('game-channel-download-show23').click();
    await view.clock.advance(0);
    assert.match(view.id('game-channel-status-show23').textContent, /Stop Play, Setup and card import/);
});

test('game channel: a downloaded set can be chosen right after the game goes back to Beta', async () => {
    let chosen = 'stable';
    const view = open({
        'get-show23': () => ({ ready: true, setUp: true, version: '1.00', folder: 'Q:\\Fixture\\Show23', runtimeUpdateVersion: chosen === 'beta' ? '0.2.10-beta.1' : '' }),
        'set-game-channel': ({ channel: value }) => { chosen = value; return true; },
        'get-game-channel': () => channel(chosen === 'beta' ? { setting: 'beta', channel: 'beta', phase: 'ready', latest: '0.2.10-beta.1' } :
            { setting: 'stable', channel: 'stable', phase: 'up-to-date' })
    });
    await view.clock.advance(0);
    const button = view.id('settings-update-runtime-show23');
    assert.equal(button.hidden, true);
    const select = view.id('game-channel-show23');
    for (const [value, hidden] of [['beta', false], ['stable', true]]) {
        select.value = value;
        select.dispatchEvent(new view.window.Event('change'));
        await view.clock.advance(0);
        assert.equal(button.hidden, hidden, value);
    }
});

test('game channel: offline mode and errors are reported, and every string exists in every language', async () => {
    const view = open({ 'get-game-channel': channel({ phase: 'offline' }) });
    await view.clock.advance(0);
    assert.match(view.id('game-channel-status-show23').textContent, /Offline mode is on/);
    const i18n = view.window.LauncherI18n;
    const keys = ['name', 'follow', 'installed', 'notSetUp', 'checking', 'upToDate', 'available', 'download',
                  'downloading', 'ready', 'unpublished', 'offline', 'error', 'busy', 'mb', 'kb',
                  'homeDownload', 'homeOffer', 'homeCached', 'homeOffline', 'homeRetry', 'homeZip', 'homeCanceled',
                  'installing', 'installFailed', 'checkFailed'];
    for (const language of ['en', 'fr', 'es', 'ru']) {
        i18n.setLanguage(language);
        for (const key of keys) assert.notEqual(i18n.t('gameChannel.' + key), 'gameChannel.' + key, `${language} ${key}`);
        assert.match(i18n.t('gameChannel.ready', { version: '0.2.10' }), new RegExp(i18n.t('runtimeChange.update')), language);
    }
});

function missingRuntime(replies = {}) {
    const version = '0.1.2-beta.1';
    const show24 = {
        key: 'show24', displayName: 'MLB The Show 24', features: { runtimeChannel: true },
        commands: { status: 'get-show24', setup: 'setup-show24', setupStatus: 'get-show24-setup' }
    };
    const missing = { ready: false, setUp: true, runtimeUnavailable: true, folder: 'Q:/Fixture/Show24' };
    let phase = 'idle';
    let ready = false;
    let canceled = false;
    const status = () => channel({
        game: 'show24', installed: ready ? version : '', bundled: '', channel: 'beta', phase,
        latest: phase === 'idle' ? '' : version, missing: 5 * 1024 * 1024,
        busy: phase === 'downloading' || phase === 'installing', done: 2, total: 5, canceled
    });
    const view = open({
        'get-games': [show24],
        'get-show24': () => ready ? { ...missing, ready: true, runtimeUnavailable: false } : missing,
        'check-game-channel': () => { phase = 'available'; return true; },
        'get-game-channel': status,
        'download-game-channel': () => { phase = 'downloading'; return true; },
        'cancel-game-channel': () => { phase = 'available'; canceled = true; return true; },
        ...replies
    });
    const finish = () => { phase = 'up-to-date'; ready = true; };
    return { ...view, version, missing, status, finish, setPhase: reply => { phase = reply; } };
}

test('Home runtime download automatically checks the selected channel, installs on click and enables Play', async () => {
    const view = missingRuntime();
    await view.clock.advance(0);
    assert.equal(view.sent('check-game-channel').length, 1);
    assert.equal(view.sent('download-game-channel').length, 0);
    assert.equal(view.id('play').disabled, true);
    assert.match(view.id('home-runtime-action').textContent, /Download engine and server 0\.1\.2-beta\.1 · 5\.0 MB/);
    view.id('home-runtime-action').click();
    await view.clock.advance(0);
    const request = view.sent('download-game-channel')[0].payload;
    assert.equal(request.version, view.version);
    assert.equal(request.activate, true);
    assert.equal(view.id('home-runtime-progress').getAttribute('value'), '2');
    assert.match(view.id('home-runtime-progress-label').textContent, /40%/);
    view.setPhase('installing');
    await view.clock.advance(400);
    assert.match(view.id('home-runtime-status').textContent, /Installing/);
    assert.equal(view.id('home-runtime-cancel').hidden, true);
    view.finish();
    await view.clock.advance(400);
    assert.equal(view.id('play').disabled, false);
    assert.equal(view.id('home-runtime-download').hidden, true);
});

test('A set downloaded from Settings before any install is offered on Home, and Settings points there', async () => {
    // The game is set up with no engine and server; 0.1.6 was downloaded in the game’s Updates (not installed).
    const version = '0.1.6';
    const show24 = {
        key: 'show24', displayName: 'MLB The Show 24', features: { runtimeChannel: true },
        commands: { status: 'get-show24', setup: 'setup-show24', setupStatus: 'get-show24-setup' }
    };
    // Play would stage the downloaded set too (runtimeFresh), so both routes stay open.
    const missing = { ready: false, setUp: true, runtimeUnavailable: true, runtimeFresh: true,
        runtimeFreshSource: 'channel', folder: 'Q:/Fixture/Show24' };
    let ready = false;
    const view = open({
        'get-settings': { offline: false, channel: 'stable' },
        'get-games': [show24],
        'get-show24': () => ready ? { ...missing, ready: true, runtimeUnavailable: false, runtimeFresh: false } : missing,
        'check-game-channel': () => true,
        'get-game-channel': () => channel({
            game: 'show24', installed: ready ? version : '', bundled: '', cached: ready ? '' : version,
            firstInstall: !ready, channel: 'stable', phase: 'up-to-date', latest: version, missing: 0
        }),
        'download-game-channel': () => { ready = true; return true; }
    });
    await view.clock.advance(0);
    assert.equal(view.id('game-channel-status-show24').textContent,
        '0.1.6 is downloaded but not installed yet. On the game page, choose Install engine and server 0.1.6.');
    assert.equal(view.id('home-runtime-download').hidden, false);
    assert.equal(view.id('home-runtime-action').textContent, 'Install engine and server 0.1.6');
    assert.equal(view.id('home-runtime-action').disabled, false);
    assert.equal(view.id('play').disabled, false);
    view.id('home-runtime-action').click();
    await view.clock.advance(0);
    const request = view.sent('download-game-channel')[0].payload;
    assert.equal(request.version, version);
    assert.equal(request.activate, true);
    await view.clock.advance(400);
    assert.equal(view.id('play').disabled, false);
    assert.equal(view.id('home-runtime-download').hidden, true);
});

test('Home runtime download can be canceled and the same version remains available', async () => {
    const view = missingRuntime();
    await view.clock.advance(0);
    view.id('home-runtime-action').click();
    await view.clock.advance(0);
    assert.equal(view.id('home-runtime-cancel').hidden, false);
    view.id('home-runtime-cancel').click();
    await view.clock.advance(400);
    assert.equal(view.sent('cancel-game-channel')[0].payload.game, 'show24');
    assert.match(view.id('home-runtime-status').textContent, /Download canceled/);
    assert.equal(view.id('home-runtime-action').disabled, false);
    assert.equal(view.id('play').disabled, true);
});

test('Home runtime download refreshes Play if the completed offer was replaced by a different channel', async () => {
    const view = missingRuntime();
    await view.clock.advance(0);
    view.id('home-runtime-action').click();
    await view.clock.advance(0);
    view.finish();
    view.setPhase('idle');
    await view.clock.advance(400);
    assert.equal(view.id('play').disabled, false);
    assert.equal(view.id('home-runtime-download').hidden, true);
});

test('Home runtime download tells offline players to connect and sends no request', async () => {
    const view = missingRuntime({ 'get-settings': { offline: true, language: 'en' } });
    await view.clock.advance(0);
    assert.equal(view.id('home-runtime-action').hidden, true);
    assert.match(view.id('game-source-notice').textContent, /Connect to the internet/);
    assert.equal(view.sent('check-game-channel').length, 0);
    assert.equal(view.sent('download-game-channel').length, 0);
});

test('Home runtime download retries a failed check without downloading', async () => {
    const view = missingRuntime();
    let attempts = 0;
    view.backend['check-game-channel'] = () => {
        view.setPhase(++attempts === 1 ? 'error' : 'available');
        return true;
    };
    view.backend['get-game-channel'] = () => {
        const status = view.status();
        return status.phase === 'error' ? { ...status, latest: '', error: 'fixture check error' } : status;
    };
    await view.clock.advance(0);
    assert.match(view.id('home-runtime-status').textContent, /fixture check error/);
    assert.equal(view.id('home-runtime-action').textContent, 'Retry');
    view.id('home-runtime-action').click();
    await view.clock.advance(0);
    assert.equal(attempts, 2);
    assert.match(view.id('home-runtime-action').textContent, /Download engine and server/);
    assert.equal(view.sent('download-game-channel').length, 0);
});

test('Home runtime download retries a failed download with the same selected offer', async () => {
    const view = missingRuntime();
    let attempts = 0;
    view.backend['download-game-channel'] = () => {
        view.setPhase(++attempts === 1 ? 'error' : 'downloading');
        return true;
    };
    view.backend['get-game-channel'] = () => {
        const status = view.status();
        return status.phase === 'error' ? { ...status, error: 'fixture download error', downloadAssets: [{}] } : status;
    };
    await view.clock.advance(0);
    view.id('home-runtime-action').click();
    await view.clock.advance(0);
    assert.match(view.id('home-runtime-status').textContent, /fixture download error/);
    view.id('home-runtime-action').click();
    await view.clock.advance(0);
    assert.equal(view.sent('check-game-channel').length, 1);
    assert.equal(view.sent('download-game-channel').length, 2);
    assert.equal(view.sent('download-game-channel')[1].payload.version, view.version);
    view.finish();
    await view.clock.advance(400);
    assert.equal(view.id('play').disabled, false);
});

test('Set up with no runtime returns to the download panel and the ZIP link opens the game’s Settings', async () => {
    const view = missingRuntime();
    let setup = false;
    const folders = ['Q:/Fixture/Show24 base', 'Q:/Fixture/Show24'];
    view.backend['browse-folder'] = () => folders.shift();
    view.backend['get-show24'] = () => setup ? view.missing : {};
    view.backend['setup-show24'] = () => ({ busy: true });
    view.backend['get-show24-setup'] = () => {
        setup = true;
        return { busy: false, stages: { finish: { state: 'done', findings: [] } } };
    };
    await view.clock.advance(0);
    view.id('setup-open').click();
    view.id('base-choose').click();
    await view.clock.advance(0);
    view.id('install-folder').click();
    await view.clock.advance(0);
    view.id('setup-continue').click();
    await view.clock.advance(0);
    assert.equal(view.id('setup').hidden, true);
    assert.equal(view.id('home-runtime-download').hidden, false);
    assert.equal(view.sent('check-game-channel').length, 1);
    assert.equal(view.sent('download-game-channel').length, 0);
    view.id('home-runtime-zip').click();
    await view.clock.advance(0);
    assert.equal(view.id('game-settings-page').hidden, false);
    assert.equal(view.id('game-settings-updates').contains(view.id('game-channel-import-show24')), true);
});

test('game channel: activating a downloaded set updates the installed release and the combined version row', async () => {
    let active = '0.2.9';
    const parts = () => ({ parts: ['emulator', 'server', 'profile'].map(part => ({ part, version: active, bundled: true,
        source: active === '0.2.10' ? 'channel' : 'launcher' })) });
    const view = open({
        'get-show23': () => active === '0.2.10' ? { ready: true, setUp: true, version: '1.00', runtimeRollbackVersion: '0.2.9' } :
            { ready: true, setUp: true, version: '1.00', runtimeUpdateVersion: '0.2.10' },
        'get-parts': parts,
        'get-game-channel': () => channel({ installed: active, latest: '0.2.10', phase: active === '0.2.10' ? 'idle' : 'ready' }),
        'change-runtime': () => { active = '0.2.10'; return true; },
        'get-runtime-repair': { busy: false, success: true }
    });
    view.window.showMessageBox = async () => 1;
    await view.clock.advance(0);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    assert.equal(view.id('game-channel-version-show23').textContent, 'Engine and server 0.2.9');
    assert.match(view.id('game-channel-status-show23').textContent, /0\.2\.10 is downloaded/);
    view.id('settings-update-runtime-show23').click();
    await view.clock.advance(0);
    assert.equal(view.sent('change-runtime').at(-1).payload.version, '0.2.10');
    assert.equal(view.id('game-channel-status-show23').textContent, 'Downloaded update');
    assert.equal(view.id('game-channel-version-show23').textContent, 'Engine and server 0.2.10');
});

const fourParts = { busy: false, parts: [
    { part: 'launcher', version: '1.0.0' },
    ...['emulator', 'server', 'profile'].map(part => ({ part, version: '0.2.9', bundled: true, source: 'launcher' }))
] };

test('game channel: Show 26 shows missing parts, Update, trial confirmation and Restore previous', async () => {
    const show26 = { key: 'show26', displayName: 'MLB The Show 26',
        features: { runtimeChannel: true, preview: true }, commands: { status: 'get-show26' } };
    const version = '0.1.7-fixture.1';
    let phase = 'available';
    const view = open({
        'get-games': [show26],
        'get-show26': { ready: true, setUp: true },
        'get-game-channel': () => channel({ game: 'show26', multipart: true, latest: version, phase,
            installed: phase === 'up-to-date' ? version : '0.1.7-fixture',
            restore: ['pending', 'up-to-date'].includes(phase) ? '0.1.7-fixture' : '',
            hasRun: true, missing: 2048, keptBytes: 2 * 1024 * 1024, requiresOnline: true }),
        'download-game-channel': () => { phase = 'ready'; return true; },
        'update-show26-package': () => { phase = 'pending'; return true; },
        'restore-show26-package': () => { phase = 'ready'; return true; }
    });
    await view.clock.advance(0);
    assert.match(view.id('game-channel-status-show26').textContent, /2 KB to download/);
    view.id('game-channel-download-show26').click();
    await view.clock.advance(400);
    const update = view.id('settings-update-show26');
    assert.equal(update.textContent, 'Update');
    update.click();
    await view.clock.advance(400);
    assert.equal(view.sent('update-show26-package').at(-1).payload.version, version);
    assert.match(view.id('show26-confirmation').textContent, /local Diamond Dynasty server/);
    assert.equal(view.id('game-channel-version-show26').textContent, 'Package version 0.1.7-fixture');
    assert.match(view.id('show26-kept-space').textContent, /2\.0 MB/);
    phase = 'confirming';
    await view.window.GameChannelView.reread();
    assert.equal(view.id('show26-confirmation').textContent, 'Confirming update…');
    assert.equal(view.id('game-channel-version-show26').textContent, 'Package version 0.1.7-fixture');
    phase = 'pending';
    await view.window.GameChannelView.reread();
    assert.match(view.id('show26-confirmation').textContent, /local Diamond Dynasty server/);
    phase = 'up-to-date';
    await view.window.GameChannelView.reread();
    assert.equal(view.id('game-channel-version-show26').textContent, 'Package version ' + version);
    const restore = view.id('settings-restore-show26');
    assert.equal(restore.textContent, 'Restore previous package (0.1.7-fixture)');
    restore.click();
    await view.clock.advance(400);
    assert.equal(view.sent('restore-show26-package').at(-1).payload.version, '0.1.7-fixture');
    const i18n = view.window.LauncherI18n;
    for (const language of ['en', 'fr', 'es', 'ru']) {
        i18n.setLanguage(language);
        assert.notEqual(i18n.t('play.confirming'), 'play.confirming', language);
        for (const key of ['cachedParts', 'partsReady', 'preparingUpdate', 'pending', 'pendingOnline', 'update', 'restore', 'legacyReview']) {
            assert.notEqual(i18n.t('show26.' + key, { version, count: 1 }), 'show26.' + key, language);
        }
    }
});

test('game channel: main Settings keeps launcher updates and checks the game channel', async () => {
    const view = open({ 'get-games': [show23], 'get-parts': fourParts, 'check-game-channel': () => true });
    await view.clock.advance(0);
    view.id('settings').click();
    await view.clock.advance(0);
    const box = view.id('game-channels');
    const [group] = box.children;
    assert.equal(box.children.length, 1);
    assert.equal(group.getAttribute('aria-labelledby'), 'game-group-show23');
    assert.equal(view.id('game-group-show23').textContent, 'MLB The Show 23');
    assert.equal(group.querySelector('label').getAttribute('for'), 'game-channel-show23');
    assert.equal(view.id('settings-launcher').querySelector('table'), null);
    assert.equal(view.id('settings-page').contains(group), false);
    assert.equal(view.id('settings-launcher').contains(view.id('check-parts')), true);

    view.id('check-parts').click();
    await view.clock.advance(1000);
    assert.equal(view.sent('check-game-channel').length, 1);
    assert.deepEqual(box.children, [group]);
});

test('game channel: the older bridge still shows a combined Show 23 row', async () => {
    const view = open({ 'get-games': [], 'get-parts': fourParts });
    await view.clock.advance(0);
    assert.equal(view.id('game-channels').hidden, true);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    assert.equal(view.id('game-channel-version-show23').textContent, 'Engine and server 0.2.9');
    assert.equal(view.id('game-settings-updates').contains(view.id('settings-update-runtime-show23')), true);
});

test('game channel: Update and Restore sit in the Show 23 group, launcher checks stay in the Launcher section', async () => {
    let active = '0.2.9';
    const view = open({
        'get-show23': () => active === '0.2.10' ? { ready: true, setUp: true, version: '1.00', runtimeRollbackVersion: '0.2.9' } :
            { ready: true, setUp: true, version: '1.00', runtimeUpdateVersion: '0.2.10' },
        'get-parts': fourParts,
        'get-game-channel': () => channel({ installed: active, latest: '0.2.10', phase: active === '0.2.10' ? 'idle' : 'ready' }),
        'change-runtime': () => { active = '0.2.10'; return true; },
        'get-runtime-repair': { busy: false, success: true }
    });
    view.window.showMessageBox = async () => 1;
    await view.clock.advance(0);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    const [group] = view.id('game-settings-updates').querySelectorAll('.game-group');
    assert.equal(group.querySelector('table'), null);
    const update = view.id('settings-update-runtime-show23');
    const restore = view.id('settings-rollback-runtime-show23');
    assert.equal(group.contains(update) && group.contains(restore) && group.contains(view.id('settings-runtime-result-show23')), true);
    assert.equal(view.id('runtime-action-buttons-show23').hidden, false);
    assert.equal(update.hidden, false);
    assert.equal(restore.hidden, true);
    assert.equal(update.getAttribute('aria-labelledby'), 'game-group-show23 settings-update-runtime-show23');
    assert.equal(restore.getAttribute('aria-labelledby'), 'game-group-show23 settings-rollback-runtime-show23');
    const shared = view.id('check-parts').parentNode;
    assert.equal(view.id('game-channels').contains(shared), false);
    assert.equal(view.id('launcher-update-row').contains(shared), true);
    assert.equal(group.contains(view.id('game-check-parts-show23')), true);
    assert.equal(view.id('launcher-update-row').contains(view.id('switch-stable')), true);
    assert.equal(view.id('launcher-update-row').contains(view.id('retry-launcher-version')), true);

    update.click();
    await view.clock.advance(0);
    assert.equal(view.sent('change-runtime').at(-1).payload.version, '0.2.10');
    assert.match(view.id('settings-runtime-result-show23').textContent, /Updated the engine and server to 0\.2\.10/);
    assert.equal(update.hidden, true);
    assert.equal(restore.hidden, false);
    assert.equal(view.id('runtime-action-buttons-show23').hidden, true);
    assert.equal(group.contains(restore), true);
});

test('game channel: with nothing to update or restore, the Show 23 group has no runtime action buttons', async () => {
    const view = open({ 'get-parts': fourParts });
    await view.clock.advance(0);
    view.id('settings').click();
    await view.clock.advance(0);
    assert.equal(view.id('settings-update-runtime-show23').hidden && view.id('settings-rollback-runtime-show23').hidden, true);
    assert.equal(view.id('runtime-action-buttons-show23').hidden, true);
    assert.equal(view.document.querySelector('[data-game-group="show23"]').contains(view.id('game-check-parts-show23')), true);
});

test('game channel: the Download button is read with the game name and sits in that game group', async () => {
    const view = open({ 'get-game-channel': channel({ phase: 'available', latest: '0.2.10', missing: 5 * 1024 * 1024 }) });
    await view.clock.advance(0);
    view.id('settings').click();
    await view.clock.advance(0);
    const download = view.id('game-channel-download-show23');
    assert.equal(download.hidden, false);
    assert.equal(download.getAttribute('aria-labelledby'), 'game-group-show23 game-channel-download-show23');
    assert.equal(view.document.querySelector('[data-game-group="show23"]').contains(download), true);
});

// The MLB The Show 24 tile as get-games lists it: no versions panel, its own runtime channel.
const show24 = {
    key: 'show24', displayName: 'MLB The Show 24', titleId: 'CUSA43942', state: 'notSetUp', art: { card: '', banner: '' },
    features: { versions: false, runtimeChannel: true },
    commands: {
        status: 'get-show24', setup: 'setup-show24', setupStatus: 'get-show24-setup', cancelSetup: 'cancel-show24-setup',
        play: 'play-show24', playStatus: 'get-show24-play', stopPlay: 'stop-show24-play', verify: 'verify-show24',
        verifyStatus: 'get-show24-verify', repair: 'repair-show24-runtime', changeRuntime: 'change-show24-runtime',
        runtimeStatus: 'get-show24-runtime-repair'
    }
};
const notInstalled = game => channel({ game, installed: '', bundled: game === 'show23' ? '0.2.9' : '' });
const follows = (view, game) => view.id('game-channel-' + game).querySelectorAll('option')[0].textContent;

test('game channel: every row keeps its dropdown above the primary controls and its restore details below the status', async () => {
    const show20 = { ...show24, key: 'show20', displayName: 'MLB The Show 20',
        commands: { status: 'get-show20', changeRuntime: 'change-show20-runtime' } };
    const show26 = { key: 'show26', displayName: 'MLB The Show 26',
        features: { runtimeChannel: true, preview: true }, commands: { status: 'get-show26' } };
    const settings = { playerName: 'Player', language: 'en', offline: false, channel: 'stable' };
    const view = open({
        'get-settings': () => settings,
        'save-setting': ({ key, value }) => { settings[key] = value; return true; },
        'get-games': [show20, show23, show24, show26],
        'get-show20': { ready: true, setUp: true },
        'get-show23': { ready: true, setUp: true, runtimeRollbackBlocked: true },
        'get-show24': { ready: true, setUp: true, runtimeRollbackVersion: '0.1.1' },
        'get-show26': { ready: true, setUp: true },
        'get-game-channel': ({ game }) => channel({ game, ...(game === 'show26' ? {
            multipart: true, phase: 'pending', latest: '0.1.8', restore: '0.1.7',
            requiresOnline: true, error: 'Start did not finish.', keptBytes: 2 * 1024 * 1024, legacyReview: 1
        } : {}) })
    });
    await view.clock.advance(0);
    view.id('settings').click();
    await view.clock.advance(0);
    for (const game of ['show20', 'show23', 'show24', 'show26']) {
        const row = view.document.querySelector('[data-game-group="' + game + '"]');
        const [text, controls] = row.querySelector('.game-version-row').children;
        const status = view.id('game-channel-status-' + game);
        const details = text.querySelector('.update-details');
        assert.equal(row.querySelector('.game-channel-row').contains(view.id('game-channel-' + game)), true, game);
        assert.equal(controls.querySelectorAll('button').every(button => !/rollback|restore/.test(button.id)), true, game);
        assert.equal(text.children[text.children.indexOf(status) + 1], details, game);
    }
    const details = game => view.document.querySelector('[data-game-group="' + game + '"] .update-details');
    assert.equal(details('show20').children.every(child => child.hidden), true);
    assert.equal(view.id('settings-runtime-note-show23').textContent, 'Restore unavailable: the newer server has already run.');
    assert.match(view.id('settings-runtime-note-show23').title, /could overwrite progress/);
    assert.equal(details('show23').contains(view.id('settings-runtime-note-show23')), true);
    assert.equal(view.id('settings-rollback-runtime-show23').hidden, true);
    const restore24 = view.id('settings-rollback-runtime-show24');
    assert.equal(details('show24').contains(restore24), true);
    assert.equal(restore24.textContent, 'Restore previous engine and server (0.1.1)');
    assert.equal(restore24.hidden, false);
    for (const id of ['settings-restore-show26', 'show26-confirmation', 'show26-update-note',
        'show26-kept-space', 'show26-legacy-review']) {
        const detail = view.id(id);
        assert.equal(view.document.querySelector('[data-game-group="show26"]').contains(detail), true, id);
        assert.equal(detail.hidden, false, id);
    }
    assert.equal(view.id('settings-restore-show26').textContent, 'Restore previous package (0.1.7)');
    assert.match(view.id('show26-confirmation').textContent, /local Diamond Dynasty server/);
    for (const [language, engine, pkg, blocked] of [
        ['fr', 'Restaurer le moteur et le serveur précédents', 'Restaurer le paquet précédent', /^Restauration indisponible/],
        ['es', 'Restaurar el motor y el servidor anteriores', 'Restaurar el paquete anterior', /^Restauración no disponible/],
        ['ru', 'Восстановить прежний движок и сервер', 'Восстановить предыдущий пакет', /^Восстановление недоступно/]
    ]) {
        const choice = view.id('language');
        choice.value = language;
        choice.dispatchEvent(new view.window.Event('change'));
        await view.clock.advance(0);
        assert.equal(restore24.textContent, engine + ' (0.1.1)', language);
        assert.equal(view.id('settings-restore-show26').textContent, pkg + ' (0.1.7)', language);
        assert.match(view.id('settings-runtime-note-show23').textContent, blocked, language);
    }
});

test('game channel: a first start on Beta reads the rows again once the start is confirmed, and they say Beta', async () => {
    // A fresh package starts as a trial: until the page confirms the start, the backend answers commands
    // that change nothing except a short list, and get-game-channel used to get an empty answer.
    let confirmed = false;
    const reread = [];
    const view = open({
        'get-settings': { playerName: 'Player', language: 'en', offline: false, channel: 'beta' },
        'get-games': [show23, show24],
        'get-show23': { ready: false, setUp: false, folder: '' },
        'get-show24': { ready: false, setUp: false, folder: '' },
        'get-startup': () => confirmed ? {} : { waiting: true },
        'confirm-launcher-started': () => { confirmed = true; return true; },
        'get-game-channel': payload => {
            if (!confirmed) return {};
            reread.push(payload.game);
            return { ...notInstalled(payload.game), channel: 'beta' };
        }
    });
    await view.clock.advance(0);
    // Before the answer arrives the row already names the launcher's channel.
    for (const game of ['show23', 'show24']) assert.equal(follows(view, game), 'Same as the launcher (Beta)', game);
    await view.clock.advance(1000);
    assert.ok(view.sent('get-game-channel').some(row => row.payload.game === 'show24'));
    view.id('settings').click();
    await view.clock.advance(0);
    for (const game of ['show23', 'show24']) {
        assert.equal(view.id('game-channel-' + game).value, '', game);
        assert.equal(follows(view, game), 'Same as the launcher (Beta)', game);
        assert.match(view.id('game-channel-status-' + game).textContent, /Not set up|Not installed/, game);
    }
    assert.deepEqual(reread.slice(0, 2), ['show23', 'show24'], 'read again after the confirmation');
});

test('game channel: switching the launcher channel renames "Same as the launcher" at once, for every game', async () => {
    let launcher = 'stable';
    const view = open({
        'get-settings': () => ({ playerName: 'Player', language: 'en', offline: false, channel: launcher }),
        'get-games': [show23, show24],
        'get-show24': { ready: false, setUp: false, folder: '' },
        'save-setting': payload => { if (payload.key === 'channel') launcher = payload.value; return true; },
        'get-game-channel': payload => ({ ...notInstalled(payload.game), channel: launcher })
    });
    await view.clock.advance(0);
    view.id('settings').click();
    await view.clock.advance(0);
    for (const game of ['show23', 'show24']) assert.equal(follows(view, game), 'Same as the launcher (Stable)', game);

    view.id('channel-beta').click();
    await view.clock.advance(0);
    assert.equal(JSON.stringify(view.sent('save-setting').at(-1).payload), JSON.stringify({ key: 'channel', value: 'beta' }));
    for (const game of ['show23', 'show24']) assert.equal(follows(view, game), 'Same as the launcher (Beta)', game);
    await view.clock.advance(1000);
    for (const game of ['show23', 'show24']) assert.equal(follows(view, game), 'Same as the launcher (Beta)', game);

    view.id('channel-stable').click();
    await view.clock.advance(1000);
    for (const game of ['show23', 'show24']) assert.equal(follows(view, game), 'Same as the launcher (Stable)', game);
    // A game with its own channel keeps it whichever the launcher uses.
    assert.equal(view.id('game-channel-show23').querySelectorAll('option')[2].textContent, 'Beta');
});

test('game channel: a game with its own channel still names the launcher channel in "Same as the launcher"', async () => {
    const view = open({
        'get-settings': { playerName: 'Player', language: 'en', offline: false, channel: 'beta' },
        'get-games': [show23, show24],
        'get-show24': { ready: false, setUp: false, folder: '' },
        'get-game-channel': payload => ({ ...notInstalled(payload.game), setting: payload.game === 'show23' ? 'stable' : '',
            channel: payload.game === 'show23' ? 'stable' : 'beta' })
    });
    await view.clock.advance(0);
    view.id('settings').click();
    await view.clock.advance(0);
    assert.equal(view.id('game-channel-show23').value, 'stable');
    assert.equal(follows(view, 'show23'), 'Same as the launcher (Beta)');
    assert.equal(view.id('game-channel-show24').value, '');
    assert.equal(follows(view, 'show24'), 'Same as the launcher (Beta)');
});

test('game channel: a downloaded ZIP is picked and a mismatch shows the expected asset and release link', async () => {
    let importError = '';
    const view = open({
        'get-game-channel': () => channel({ phase: 'available', latest: '0.3.1', importError,
            downloadAssets: [{ name: 'show23-engine-0.3.1.zip', size: 528038544 }], releasePage: true }),
        'browse-zip-files': ['Q:\\already-downloaded.zip'],
        'download-game-channel': () => { importError = 'mismatch'; return true; },
        'open-game-release': true
    });
    await view.clock.advance(0);
    view.id('game-channel-import-show23').querySelector('button').click();
    await view.clock.advance(0);
    assert.equal(view.sent('browse-zip-files').length, 1);
    assert.deepEqual(Array.from(view.sent('download-game-channel').at(-1).payload.downloadFiles),
        ['Q:\\already-downloaded.zip']);
    assert.match(view.id('game-channel-import-show23').textContent,
        /This isn’t show23-engine-0\.3\.1\.zip \(528 MB\)\. Download that file from the release page\./);
    view.id('game-channel-import-show23').querySelectorAll('button')[1].click();
    await view.clock.advance(0);
    assert.equal(view.sent('open-game-release').at(-1).payload.game, 'show23');
});

test('test kit: idle Settings picker offers Restore and cancels without an install', async () => {
    const view = open({
        'get-game-channel': channel({ kitAccess: true }),
        'browse-zip-files': ['Q:\\kit.zip'],
        'game-test-kit': ({ action }) => action === 'status' ?
            { phase: 'confirm', title: 'Fixture test', ticket: 'local', base: '0.2.9', version: '0.2.10-0.test.1' } : true
    });
    await view.clock.advance(0);
    const box = view.id('game-channel-import-show23');
    assert.equal(box.hidden, false);
    box.querySelector('button').click();
    await view.clock.advance(0);
    const [title, message, buttons] = view.messages.at(-1);
    assert.equal(title, 'Test build');
    assert.match(message, /Fixture test\nMLB The Show 23 · 0\.2\.10-0\.test\.1/);
    assert.match(message, /Restore previous engine and server brings back 0\.2\.9/);
    assert.equal(buttons[0].focus, true);
    assert.equal(buttons[0].cancel, true);
    assert.deepEqual(view.sent('game-test-kit').map(({ payload }) => payload.action), ['inspect', 'status', 'cancel']);
    assert.equal(view.sent('download-game-channel').length, 0);
});

test('test kit: keyboard Escape and pad A on the default Cancel leave the runtime alone', async () => {
    for (const input of ['key', 'pad']) {
        const view = open({
            'get-game-channel': channel({ kitAccess: true, testBuild: true }),
            'browse-zip-files': ['Q:\\kit.zip'],
            'game-test-kit': ({ action }) => action === 'status' ?
                { phase: 'confirm', title: 'Fixture test', ticket: 'local', base: '0.2.9', version: '0.2.10-0.test.1' } : true
        }, { modal: true });
        await view.clock.advance(0);
        view.id('game-settings-open').click();
        await view.clock.advance(0);
        assert.match(view.id('game-channel-version-show23').textContent, /Test build/);
        const button = view.id('game-channel-import-show23').querySelector('button');
        button.focus();
        button.click();
        await view.clock.advance(0);
        view.window.FocusNav.sync();
        assert.equal(view.document.activeElement.textContent, 'Cancel');
        view.window.FocusNav.press(input === 'key' ? 'Escape' : 'Enter', input);
        // The page moves the focus as soon as the box closes, before the launcher has answered.
        view.window.FocusNav.sync();
        assert.ok(view.document.activeElement === button, 'the focus returns to the game it was opened from');
        await view.clock.advance(0);
        assert.equal(view.sent('game-test-kit').at(-1).payload.action, 'cancel');
        assert.equal(view.sent('download-game-channel').length, 0);
        assert.ok(view.document.activeElement === button, 'the focus stays there');
        assert.equal(button.disabled, false);
        assert.equal(button.getAttribute('aria-disabled'), null);
    }
});

test('test kit: ordinary release ZIP continues through the original download command', async () => {
    const view = open({
        'get-game-channel': channel({ kitAccess: true, phase: 'available', latest: '0.2.10',
            downloadAssets: [{ name: 'ordinary.zip', size: 100 }] }),
        'browse-zip-files': ['Q:\\ordinary.zip'],
        'game-test-kit': ({ action }) => action === 'status' ? { phase: 'ordinary' } : true,
        'download-game-channel': true
    });
    await view.clock.advance(0);
    view.id('game-channel-import-show23').querySelector('button').click();
    await view.clock.advance(0);
    const request = view.sent('download-game-channel').at(-1).payload;
    assert.equal(request.version, '0.2.10');
    assert.deepEqual(Array.from(request.downloadFiles), ['Q:\\ordinary.zip']);
    assert.equal(view.messages.length, 0);
});

test('launcher update: Settings and the home banner offer the release ZIP picker', async () => {
    let importError = '';
    const view = open({
        'get-launcher-update': () => ({ enabled: true, canInstall: true, state: importError ? 'failed' : 'available',
            current: '1.4.0', latest: '1.4.1', downloadAssets: [{ name: 'launcher.zip', size: 528038544 }],
            importError, releasePage: true }),
        'browse-zip-files': ['Q:\\launcher.zip'],
        'start-launcher-update': () => { importError = 'space'; return true; }
    });
    await view.clock.advance(0);
    assert.equal(view.id('launcher-bar-import').hidden, false);
    view.id('launcher-settings-import').querySelector('button').click();
    await view.clock.advance(0);
    assert.deepEqual(Array.from(view.sent('start-launcher-update').at(-1).payload.downloadFiles), ['Q:\\launcher.zip']);
    assert.match(view.id('launcher-settings-import').textContent, /free space/);
});

test('All seven game pages mount their own Updates and graphics, with Set up access and focus return', async () => {
    const keys = ['show20', 'show21', 'show22', 'show23', 'show24', 'show24intl', 'show26'];
    const games = keys.map(key => ({
        ...show24, key, displayName: key === 'show24intl' ? 'MLB The Show 24 International Classic' :
            'MLB The Show ' + key.slice(4), features: { runtimeChannel: true, preview: key === 'show26' },
        commands: { ...show24.commands, status: 'get-' + key }
    }));
    const setup = new Set();
    const choices = {};
    const resolutions = {};
    const view = open({
        'get-games': games,
        ...Object.fromEntries(keys.map(key => ['get-' + key, () => ({ setUp: setup.has(key), ready: setup.has(key) })])),
        'get-game-channel': ({ game }) => channel({ game, setting: choices[game] || '', phase: 'up-to-date' }),
        'set-game-channel': ({ game, channel }) => { choices[game] = channel; return true; },
        'check-game-channel': () => true,
        'get-settings': payload => ({ language: 'en', resolution: resolutions[payload?.game] || '720p' }),
        'save-setting': ({ key, game, value }) => {
            if (key === 'resolution') resolutions[game] = value;
            return true;
        },
        'get-show26-render-size': { value: '1080p', sizes: ['full', '1080p'],
            shadows: { offered: true }, spreadLighting: { offered: true } }
    });
    await view.clock.advance(0);
    const nav = view.window.FocusNav;
    const id = view.id;
    for (const key of keys) {
        id(key).click();
        await view.clock.advance(0);
        const manage = id('manage-updates');
        const settings = id('game-settings-open');
        const select = id('game-channel-' + key);
        const group = select.closest('.game-group');
        assert.equal(settings.hidden, false, key);
        manage.focus();
        manage.click();
        await view.clock.advance(0);
        assert.equal(id('setup').hidden, false, key);
        assert.equal(id('setup-game-updates').contains(group), true, key);
        assert.equal(view.document.activeElement, select, key);
        select.value = 'beta';
        select.dispatchEvent(new view.window.Event('change'));
        await view.clock.advance(0);
        assert.equal(choices[key], 'beta');
        nav.sync();
        nav.press('Escape', 'pad');
        await view.clock.advance(0);
        assert.equal(id('game-page').hidden, false, key);
        assert.equal(view.document.activeElement, manage, key);
        setup.add(key);
        id(key).click();
        await view.clock.advance(0);
        assert.equal(settings.hidden, false, key);
        settings.focus();
        settings.click();
        await view.clock.advance(0);
        assert.equal(id('game-settings-back').textContent, games.find(game => game.key === key).displayName);
        assert.equal(view.document.activeElement, id('game-settings-back'), key);
        assert.deepEqual(id('game-settings-updates').querySelectorAll('.game-group'), [group]);
        assert.equal(select.value, 'beta');
        assert.equal(view.document.querySelectorAll('#game-channel-' + key).length, 1);
        assert.equal(id('resolution-row').hidden, key === 'show26');
        for (const row of ['show26-render-row', 'show26-shadows-row', 'show26-spread-lighting-row'])
            assert.equal(id(row).hidden, key !== 'show26', row + ' on ' + key);
        if (key !== 'show26') {
            const resolution = id('resolution');
            assert.equal(resolution.value, '720p', key);
            resolution.focus();
            nav.sync();
            nav.press('Enter', 'pad');
            nav.press('ArrowDown', 'pad');
            nav.press('Enter', 'pad');
            await view.clock.advance(0);
            assert.equal(resolutions[key], '1080p', key);
        }
        id('game-settings-back').click();
        await view.clock.advance(0);
        assert.equal(view.document.activeElement, settings);
        manage.click();
        await view.clock.advance(0);
        assert.equal(id('game-settings-page').hidden, false);
        assert.equal(view.document.activeElement, select);
        const before = view.sent('check-game-channel').length;
        id('game-check-parts-' + key).click();
        await view.clock.advance(0);
        assert.deepEqual(view.sent('check-game-channel').slice(before).map(item => item.payload.game), [key]);
        // A physical press on the other input comes after the duplicate-input suppression window.
        await view.clock.advance(120);
        nav.sync();
        nav.press('Escape', 'key');
        await view.clock.advance(0);
        assert.equal(view.document.activeElement, manage);
        await view.clock.advance(120);
    }
});

test('A game update keeps the same controls and progress when moving between Settings and Set up', async () => {
    let phase = 'available';
    const view = open({
        'get-game-channel': () => channel({
            phase, latest: '0.2.10', missing: 1024, done: 512, total: 1024,
            busy: phase === 'downloading', update: { kind: 'available', version: '0.2.10' }
        }),
        'download-game-channel': () => { phase = 'downloading'; return true; }
    });
    await view.clock.advance(0);
    const id = view.id;
    const badge = id('game-update-badge');
    assert.equal(badge.hidden, false);
    badge.focus();
    badge.click();
    await view.clock.advance(0);
    assert.equal(id('game-settings-page').hidden, false);
    const download = id('game-channel-download-show23');
    const status = id('game-channel-status-show23');
    const group = status.closest('.game-group');
    assert.equal(id('game-settings-updates').contains(group), true);
    download.click();
    await view.clock.advance(0);
    assert.match(status.textContent, /50%/);
    id('game-settings-back').click();
    await view.clock.advance(0);
    assert.equal(view.document.activeElement, badge);
    id('game-more').click();
    id('setup-again').click();
    await view.clock.advance(0);
    assert.equal(id('setup-game-updates').contains(group), true);
    assert.equal(id('game-channel-status-show23'), status);
    assert.match(status.textContent, /50%/);
    id('setup-back').click();
    await view.clock.advance(0);
    id('manage-updates').click();
    await view.clock.advance(0);
    assert.equal(id('game-settings-updates').contains(group), true);
    assert.equal(id('game-channel-download-show23'), download);
    phase = 'ready';
    await view.clock.advance(500);
    assert.match(status.textContent, /0\.2\.10 is downloaded/);
});

test('The four locale dictionaries have the same message keys', () => {
    const script = fs.readFileSync(path.resolve(__dirname, '../../launcher-ui/assets/js/core/i18n.js'), 'utf8');
    const first = script.indexOf('{', script.indexOf('const translations'));
    const last = script.indexOf(';', script.lastIndexOf('}', script.indexOf('let currentLanguage')));
    const translations = JSON.parse(script.slice(first, last));
    const keys = (tree, prefix = '') => Object.entries(tree).flatMap(([key, value]) =>
        typeof value === 'object' && value !== null ? keys(value, prefix + key + '.') : [prefix + key]).sort();
    for (const language of ['es', 'fr', 'ru']) {
        assert.deepEqual(keys(translations[language]), keys(translations.en), language);
    }
});

test('Show 26 Settings keeps Controls and Cover on Wine and offers setup only on Windows', async () => {
    for (const wine of [true, false]) {
        const view = open({
            'get-games': [{ key: 'show26', wine, features: { preview: true, runtimeChannel: true },
                commands: { status: 'get-show26' } }],
            'get-show26': {},
            'get-game-channel': channel({ game: 'show26', phase: 'ready', multipart: true, hasRun: false })
        });
        await view.clock.advance(0);
        view.id('game-settings-open').click();
        await view.clock.advance(0);
        assert.equal(view.id('game-keys').hidden, false);
        assert.equal(view.id('game-cover').hidden, false);
        assert.equal(view.id('game-settings-updates').hidden, wine);
        if (wine) {
            assert.equal(view.id('settings-setup-show26'), null);
            assert.equal(view.id('game-channel-download-show26'), null);
        } else {
            assert.equal(view.id('settings-setup-show26').hidden, false);
            view.id('settings-setup-show26').click();
            await view.clock.advance(0);
            assert.equal(view.id('setup').hidden, false);
        }
    }
});
