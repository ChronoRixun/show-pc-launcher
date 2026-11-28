const assert = require('node:assert/strict');
const { page, test } = require('./harness');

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

function open(replies = {}) {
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
                  'app/game-channel-view.js', 'app/main.js'],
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

test('game channel: Settings > Updates has one row per game with a versions panel, showing the installed runtime', async () => {
    const view = open();
    await view.clock.advance(0);
    const rows = view.id('game-channels').querySelectorAll('[data-game]');
    assert.deepEqual(rows.map(row => row.dataset.game), ['show23'], 'only games whose runtime is versioned');
    assert.equal(view.id('game-channel-label-show23').textContent, 'Engine and server');
    assert.match(view.id('game-channel-status-show23').textContent, /Installed 0\.2\.9/);
    assert.equal(view.id('game-channel-show23').value, '');
    assert.match(view.id('game-channel-show23').querySelectorAll('option')[0].textContent, /Same as the launcher \(Stable\)/);
    assert.equal(view.id('game-channel-download-show23').hidden, true);
    assert.equal(view.sent('get-game-channel').at(-1).payload.game, 'show23');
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

test('game channel: offline mode and errors are reported, and every string exists in every language', async () => {
    const view = open({ 'get-game-channel': channel({ phase: 'offline' }) });
    await view.clock.advance(0);
    assert.match(view.id('game-channel-status-show23').textContent, /Offline mode is on/);
    const i18n = view.window.LauncherI18n;
    const keys = ['name', 'follow', 'installed', 'notSetUp', 'checking', 'upToDate', 'available', 'download',
                  'downloading', 'ready', 'unpublished', 'offline', 'error', 'busy', 'mb', 'kb'];
    for (const language of ['en', 'fr', 'es', 'ru']) {
        i18n.setLanguage(language);
        for (const key of keys) assert.notEqual(i18n.t('gameChannel.' + key), 'gameChannel.' + key, `${language} ${key}`);
        assert.match(i18n.t('gameChannel.ready', { version: '0.2.10' }), new RegExp(i18n.t('runtimeChange.update')), language);
    }
});

test('game channel: activating a downloaded set updates the installed release and the versions rows', async () => {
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
    view.id('settings').click();
    await view.clock.advance(0);
    assert.equal(view.id('part-status-emulator').textContent, 'Included with the launcher');
    assert.match(view.id('game-channel-status-show23').textContent, /0\.2\.10 is downloaded/);
    view.id('settings-update-runtime').click();
    await view.clock.advance(0);
    assert.equal(view.sent('change-runtime').at(-1).payload.version, '0.2.10');
    for (const part of ['emulator', 'server', 'profile'])
        assert.equal(view.id('part-status-' + part).textContent, 'Downloaded update');
    assert.match(view.id('game-channel-status-show23').textContent, /Installed 0\.2\.10/);
});

const fourParts = { busy: false, parts: [
    { part: 'launcher', version: '1.0.0' },
    ...['emulator', 'server', 'profile'].map(part => ({ part, version: '0.2.9', bundled: true, source: 'launcher' }))
] };
const layout = group => group.children.map(child => child.className);

test('game channel: with Show 23 alone, Settings > Updates puts its runtime rows and channel row under its name', async () => {
    const view = open({ 'get-games': [show23], 'get-parts': fourParts, 'check-game-channel': () => true });
    await view.clock.advance(0);
    view.id('settings').click();
    await view.clock.advance(0);
    const box = view.id('game-channels');
    const groups = box.querySelectorAll('.game-group');
    assert.deepEqual(groups.map(group => group.dataset.gameGroup), ['show23']);
    assert.equal(box.hidden, false);
    const [group] = groups;
    assert.equal(group.querySelector('.game-group-h').textContent, 'MLB The Show 23');
    assert.equal(group.getAttribute('role'), 'group');
    assert.equal(group.getAttribute('aria-labelledby'), 'game-group-show23');
    assert.deepEqual(layout(group), ['game-group-h', 'parts runtime-parts', 'game-channel-slot', 'runtime-actions']);
    assert.deepEqual(view.id('parts').children.map(row => row.dataset.part), ['launcher'], 'the launcher row stays on top');
    assert.equal(box.contains(view.id('parts')), false);
    assert.equal(group.contains(view.id('runtime-parts')), true);
    assert.deepEqual(view.id('runtime-parts').children.map(row => row.dataset.part), ['emulator', 'server', 'profile']);
    assert.equal(view.id('runtime-parts-table').getAttribute('aria-labelledby'), 'game-group-show23');
    assert.equal(view.id('game-channel-label-show23').textContent, 'Engine and server');
    assert.equal(view.id('game-channel-show23').getAttribute('aria-labelledby'), 'game-group-show23 game-channel-label-show23');

    // Check for updates repaints the rows in place: one channel row, the runtime rows still under the name.
    view.id('check-parts').click();
    await view.clock.advance(1000);
    assert.equal(view.sent('check-game-channel').length, 1);
    assert.equal(group.querySelectorAll('.game-channel').length, 1);
    assert.deepEqual(layout(group), ['game-group-h', 'parts runtime-parts', 'game-channel-slot', 'runtime-actions']);
    assert.equal(view.id('runtime-parts').children.length, 3);
});

test('game channel: without a game list the runtime rows stay under the launcher row, with no game name', async () => {
    const view = open({ 'get-games': [], 'get-parts': fourParts });
    await view.clock.advance(0);
    view.id('settings').click();
    await view.clock.advance(0);
    assert.equal(view.id('game-channels').hidden, true);
    assert.equal(view.id('game-channels').querySelectorAll('.game-group-h').length, 0);
    assert.equal(view.id('runtime-parts-table').parentNode, view.id('parts').parentNode.parentNode);
    assert.equal(view.id('runtime-parts').children.length, 3);
    const section = view.id('runtime-parts-table').parentNode.children.map(child => child.id || child.className);
    assert.deepEqual(section.slice(section.indexOf('runtime-parts-table'), section.indexOf('game-channels') + 2),
        ['runtime-parts-table', 'runtime-actions', 'game-channels', 'actions settings-actions'],
        'the update and restore buttons stay under the runtime rows, apart from Check for updates');
    assert.equal(view.id('settings-update-runtime').hasAttribute('aria-labelledby'), false);
});

test('game channel: Update and Restore sit in the Show 23 group, Check for updates stays alone below the groups', async () => {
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
    view.id('settings').click();
    await view.clock.advance(0);
    const [group] = view.id('game-channels').querySelectorAll('.game-group');
    assert.deepEqual(layout(group), ['game-group-h', 'parts runtime-parts', 'game-channel-slot', 'runtime-actions']);
    const update = view.id('settings-update-runtime');
    const restore = view.id('settings-rollback-runtime');
    assert.equal(group.contains(update) && group.contains(restore) && group.contains(view.id('settings-runtime-result')), true);
    assert.equal(view.id('runtime-action-buttons').hidden, false);
    assert.equal(update.hidden, false);
    assert.equal(restore.hidden, true);
    assert.equal(update.getAttribute('aria-labelledby'), 'game-group-show23 settings-update-runtime');
    assert.equal(restore.getAttribute('aria-labelledby'), 'game-group-show23 settings-rollback-runtime');
    const shared = view.id('check-parts').parentNode;
    assert.equal(view.id('game-channels').contains(shared), false);
    assert.deepEqual(shared.querySelectorAll('button').map(button => button.id),
        ['check-parts', 'switch-stable', 'retry-launcher-version'], 'only the launcher-wide buttons below the groups');

    update.click();
    await view.clock.advance(0);
    assert.equal(view.sent('change-runtime').at(-1).payload.version, '0.2.10');
    assert.match(view.id('settings-runtime-result').textContent, /Updated the engine and server to 0\.2\.10/);
    assert.equal(update.hidden, true);
    assert.equal(restore.hidden, false);
    assert.equal(view.id('runtime-action-buttons').hidden, false);
    assert.equal(group.contains(restore), true);
});

test('game channel: with nothing to update or restore, the Show 23 group has no button row', async () => {
    const view = open({ 'get-parts': fourParts });
    await view.clock.advance(0);
    view.id('settings').click();
    await view.clock.advance(0);
    assert.equal(view.id('settings-update-runtime').hidden && view.id('settings-rollback-runtime').hidden, true);
    assert.equal(view.id('runtime-action-buttons').hidden, true);
    assert.equal(view.document.querySelector('[data-game-group="show23"]').contains(view.id('runtime-actions')), true);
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
