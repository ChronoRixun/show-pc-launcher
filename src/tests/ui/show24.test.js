const assert = require('node:assert/strict');
const { page, test } = require('./harness');

// The MLB The Show 24 tile as get-games returns it in a test instance (between Show 23 and the fixture):
// its own card and sidebar thumb but no banner, no Show 23 features, folders only in Set up.
const show23 = {
    key: 'show23', displayName: 'MLB The Show 23', titleId: 'CUSA35521', state: 'setUp',
    art: { card: 'show23-card.png', banner: 'show23-banner.png' },
    features: { cardImport: true, mods: true, unlockAllCards: true, removeCopy: true, versions: true, matchData: true, setupPackages: true },
    commands: {
        status: 'get-show23', setup: 'setup-show23', setupStatus: 'get-setup-inputs', cancelSetup: 'cancel-setup',
        play: 'play-show23', playStatus: 'get-play', stopPlay: 'stop-play', verify: 'verify-show23',
        verifyStatus: 'get-verify', repair: 'repair-runtime', changeRuntime: 'change-runtime', runtimeStatus: 'get-runtime-repair'
    }
};
const show24 = {
    key: 'show24', displayName: 'MLB The Show 24', titleId: 'CUSA43942', playableVersion: '1.00', state: 'notSetUp',
    art: { card: 'show24-card.png', banner: '', thumb: 'show24-thumb.png' },
    features: { cardImport: false, mods: false, unlockAllCards: false, removeCopy: false, versions: false, matchData: false,
        versus: false, setupPackages: false, runtimeChannel: true },
    commands: {
        status: 'get-show24', setup: 'setup-show24', setupStatus: 'get-show24-setup', cancelSetup: 'cancel-show24-setup',
        play: 'play-show24', playStatus: 'get-show24-play', stopPlay: 'stop-show24-play', verify: 'verify-show24',
        verifyStatus: 'get-show24-verify', repair: 'repair-show24-runtime', changeRuntime: 'change-show24-runtime',
        runtimeStatus: 'get-show24-runtime-repair'
    }
};
const fixture = {
    key: 'fixture', displayName: 'Fixture', titleId: 'TEST00000', state: 'notSetUp', art: { card: '', banner: '' },
    features: { setupPackages: true },
    commands: {
        status: 'get-fixture', setup: 'setup-fixture', setupStatus: 'get-fixture-setup', cancelSetup: 'cancel-fixture-setup',
        play: 'play-fixture', playStatus: 'get-fixture-play', stopPlay: 'stop-fixture-play', verify: 'verify-fixture',
        verifyStatus: 'get-fixture-verify', repair: 'repair-fixture-runtime', changeRuntime: 'change-fixture-runtime',
        runtimeStatus: 'get-fixture-runtime-repair'
    }
};
const setUpWithoutRuntime = {
    ready: false, setUp: true, runtimeFresh: false, checkingRuntime: false, runtimeUnavailable: true,
    runtimeError: 'No runtime is installed.', version: '1.21', updated: true, folder: 'Q:\\Show24'
};

function open(overrides = {}) {
    const requests = [];
    const replies = {
        'get-settings': { playerName: 'Player', language: 'en', offline: true, channel: 'stable' },
        'get-launcher-update': { enabled: false },
        'get-games': [show23, show24, fixture],
        'get-show23': { ready: true, setUp: true, version: '1.00', folder: 'Q:\\Show23' },
        'get-show24': { ready: false, setUp: false, folder: '' },
        'get-fixture': { ready: false, setUp: false, folder: '' },
        'get-play': { phase: 'idle' },
        'get-show24-play': { phase: 'idle' },
        'browse-folder': 'Q:\\Chosen',
        ...overrides
    };
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/mods-view.js', 'app/launcher-update.js', 'app/game-channel-view.js', 'app/main.js'],
        backend: { handle(command, payload) {
            requests.push({ command, payload });
            const reply = replies[command];
            return typeof reply === 'function' ? reply(requests, payload) : (reply ?? null);
        } }
    });
    const id = name => view.document.getElementById(name);
    const sent = command => requests.filter(item => item.command === command);
    return { ...view, requests, id, sent };
}

test('show24: the tile sits between Show 23 and the fixture with its own card and thumb', async () => {
    const view = open();
    await view.clock.advance(0);
    const buttons = view.id('game-list').querySelectorAll('[data-game]');
    assert.deepEqual(buttons.map(button => button.dataset.game), ['show23', 'show24', 'fixture']);
    assert.equal(buttons[1].querySelector('img').getAttribute('src'), './assets/img/show24-thumb.png');
    assert.equal(buttons[1].querySelector('img').getAttribute('srcset'), './assets/img/show24-thumb-2x.png 2x');
    assert.equal(buttons[1].querySelector('.nav-thumb-blank'), null);
    view.id('show24').click();
    await view.clock.advance(0);
    assert.equal(view.id('hero-title').textContent, 'MLB The Show 24');
    assert.equal(view.id('hero-card').hidden, false);
    assert.equal(view.id('hero-card').getAttribute('src'), './assets/img/show24-card.png');
    assert.equal(view.id('hero-card').getAttribute('srcset'), './assets/img/show24-card-2x.png 2x');
    assert.equal(view.id('hero-card-blank').hidden, true);
    assert.equal(view.id('home-hero').classList.contains('no-banner'), true);
    assert.equal(view.id('cards-panel').hidden, true);
    assert.equal(view.id('mods').hidden, true);
    assert.equal(view.id('match-data-open')?.hidden ?? true, true);
    assert.equal(view.id('game-state').textContent, 'Not set up');
    assert.equal(view.sent('get-show24').length >= 1, true);
});

test('show24: Set up offers unpacked folders only, and Show 23 keeps its package choice', async () => {
    const view = open({ 'setup-show24': { busy: true }, 'get-show24-setup': { busy: true, stages: {} } });
    await view.clock.advance(0);
    view.id('show24').click();
    await view.clock.advance(0);
    view.id('setup-open').click();
    await view.clock.advance(0);
    assert.equal(view.id('setup-title').textContent, 'Set up MLB The Show 24');
    assert.equal(view.id('base-kind').hidden, true);
    assert.equal(view.id('update-package').hidden, true, 'the update is a folder too');
    assert.equal(view.id('update-folder').hidden, false);
    view.id('base-package').click();
    await view.clock.advance(0);
    assert.equal(view.id('setup-unpacker').hidden, true, 'no unpacker for a folder-only game');
    view.id('base-choose').click();
    await view.clock.advance(0);
    assert.equal(view.sent('browse-folder').length, 1);
    assert.equal(view.sent('browse-file').length, 0);

    view.id('show23').click();
    await view.clock.advance(0);
    view.id('setup-open').click();
    await view.clock.advance(0);
    assert.equal(view.id('base-kind').hidden, false, 'Show 23 still offers packages');
    assert.equal(view.id('update-package').hidden, false);
});

test('show24: set up without an engine and server, the page says none is published and Play stays off', async () => {
    const view = open({ 'get-show24': setUpWithoutRuntime });
    await view.clock.advance(0);
    view.id('show24').click();
    await view.clock.advance(0);
    assert.equal(view.id('game-state').textContent, 'Game set up');
    assert.equal(view.id('game-source-notice').hidden, false);
    assert.equal(view.id('game-source-notice').textContent,
        'The engine and local server for MLB The Show 24 are not downloaded yet. In Settings > Updates, choose Check for updates, then Download.');
    assert.equal(view.id('play').disabled, true);
    assert.equal(view.id('repair-runtime').hidden, true);
    // The recorded 1.21 update is not what Play runs: the page names the 1.00 base.
    assert.match(view.id('game-meta').textContent, /^Game 1\.00 \(1\.21 update found; Play runs 1\.00\)/);
    view.id('play').click();
    await view.clock.advance(0);
    assert.equal(view.sent('play-show24').length, 0);
});

test('show24: Show 23 keeps its version line; Show 24 without an update shows 1.00', async () => {
    const view = open({ 'get-show23': { ready: true, setUp: true, version: '1.21', updated: true, folder: 'Q:\\Show23' },
        'get-show24': { ...setUpWithoutRuntime, version: '1.00', updated: false } });
    await view.clock.advance(0);
    assert.match(view.id('game-meta').textContent, /^Game 1\.21/, 'Show 23 explains the base in its versions panel');
    view.id('show24').click();
    await view.clock.advance(0);
    assert.match(view.id('game-meta').textContent, /^Game 1\.00(?! \()/);
});

test('show24: Settings > Updates has a Show 24 engine and server row that never claims a launcher runtime', async () => {
    const channel = game => ({ game, setting: '', channel: 'stable', installed: game === 'show23' ? '0.2.9' : '',
        bundled: game === 'show23' ? '0.2.9' : '', phase: game === 'show23' ? 'up-to-date' : 'unpublished', busy: false,
        latest: '', prerelease: false, missing: 0, done: 0, total: 0, error: '', checkedAt: 1 });
    const view = open({
        'get-show24': setUpWithoutRuntime,
        'get-game-channel': (requests, payload) => channel(payload.game),
        'get-parts': { parts: ['emulator', 'server', 'profile'].map(part => ({ part, version: '0.2.9', bundled: true, source: 'launcher' })) }
    });
    view.window.LauncherI18n.setLanguage('en');
    await view.clock.advance(0);
    view.id('settings').click();
    await view.clock.advance(0);
    const rows = view.id('game-channels').querySelectorAll('.game-channel');
    assert.deepEqual(rows.map(row => row.dataset.game), ['show23', 'show24'], 'no row for the fixture');
    assert.equal(view.id('game-channel-label-show24').textContent, 'Engine and server');
    assert.equal(view.id('game-channel-status-show24').textContent,
        'No engine and server update has been published on this channel yet.');
    assert.doesNotMatch(view.id('game-channel-status-show24').textContent, /Included with the launcher/);
});

test('show24: every language carries the no-engine notice', async () => {
    const view = open();
    await view.clock.advance(0);
    const i18n = view.window.LauncherI18n;
    const texts = new Set();
    for (const language of ['en', 'fr', 'es', 'ru']) {
        i18n.setLanguage(language);
        const text = i18n.t('inPlace.runtimeUnavailable', { game: 'MLB The Show 24' });
        assert.ok(text.includes('MLB The Show 24') && !text.includes('{{'), language);
        texts.add(text);
        const line = i18n.t('game.versionLineNotPlayed', { version: '1.00', update: '1.21' });
        assert.ok(line.includes('1.00') && line.includes('1.21') && !line.includes('{{'), language);
    }
    assert.equal(texts.size, 4, 'each language has its own text');
    i18n.setLanguage('en');
});

test('show24: Settings > Updates groups the rows per game: Show 23 runtime and channel, then Show 24 channel', async () => {
    const view = open({
        'get-show24': setUpWithoutRuntime,
        'get-game-channel': (requests, payload) => ({ game: payload.game, setting: '', channel: 'stable',
            installed: payload.game === 'show23' ? '0.2.9' : '', phase: payload.game === 'show23' ? 'up-to-date' : 'unpublished',
            busy: false, latest: '', missing: 0, done: 0, total: 0, error: '', checkedAt: 1 }),
        'get-parts': { parts: [{ part: 'launcher', version: '1.0.0' },
            ...['emulator', 'server', 'profile'].map(part => ({ part, version: '0.2.9', bundled: true, source: 'install' }))] }
    });
    await view.clock.advance(0);
    view.id('settings').click();
    await view.clock.advance(0);
    const box = view.id('game-channels');
    const groups = box.querySelectorAll('.game-group');
    assert.deepEqual(groups.map(group => group.dataset.gameGroup), ['show23', 'show24'], 'no group for the fixture');
    assert.deepEqual(groups.map(group => group.querySelector('.game-group-h').textContent), ['MLB The Show 23', 'MLB The Show 24']);
    const layout = group => group.children.map(child => child.className);
    assert.deepEqual(layout(groups[0]), ['game-group-h', 'parts runtime-parts', 'game-channel-slot', 'runtime-actions']);
    assert.deepEqual(layout(groups[1]), ['game-group-h', 'game-channel-slot'], 'Show 24 has no runtime rows or buttons');
    assert.equal(groups[0].contains(view.id('settings-update-runtime')) && groups[0].contains(view.id('settings-rollback-runtime')), true);
    assert.equal(groups[1].querySelectorAll('button').length, 1, 'only its hidden Download button');
    assert.equal(groups[1].querySelector('button').hidden, true);
    assert.deepEqual(view.id('parts').children.map(row => row.dataset.part), ['launcher']);
    assert.equal(box.contains(view.id('parts')), false);
    assert.deepEqual(groups[0].querySelectorAll('[data-part]').map(row => row.dataset.part), ['emulator', 'server', 'profile']);
    assert.equal(groups[0].querySelector('#part-status-emulator').textContent, 'From the install folder');
    assert.deepEqual(groups.map(group => group.querySelector('.game-channel').dataset.game), ['show23', 'show24']);
    assert.equal(view.id('game-channel-show24').getAttribute('aria-labelledby'), 'game-group-show24 game-channel-label-show24');
    for (const language of ['fr', 'es', 'ru']) {
        view.window.LauncherI18n.setLanguage(language);
        view.window.GameChannelView.render();
        const label = view.id('game-channel-label-show24').textContent;
        assert.ok(label && !label.includes('{{') && label !== 'gameChannel.name' && label !== 'Engine and server', language);
        assert.equal(view.id('game-group-show24').textContent, 'MLB The Show 24', 'game names are not translated');
    }
    view.window.LauncherI18n.setLanguage('en');
});

test('show24: a set downloaded from its channel is named as downloaded, not bundled, until Play installs it', async () => {
    const fresh = { ready: false, setUp: true, runtimeFresh: true, runtimeFreshSource: 'channel', checkingRuntime: false,
        version: '1.21', updated: true, folder: 'Q:\Show24' };
    const expected = {
        en: 'The downloaded engine and server will be installed when you press Play.',
        fr: 'Les fichiers du jeu téléchargés seront installés en lançant le jeu.',
        es: 'Los archivos del juego descargados se instalarán al jugar.',
        ru: 'Загруженные файлы игры будут установлены при запуске игры.'
    };
    const bundled = {
        en: 'The bundled runtime will be installed when you press Play.',
        fr: 'Les composants inclus seront installés en lançant le jeu.',
        es: 'Los componentes incluidos se instalarán al jugar.',
        ru: 'Встроенные компоненты будут установлены при запуске игры.'
    };
    for (const language of ['en', 'fr', 'es', 'ru']) {
        const view = open({ 'get-show24': fresh, 'play-show24': true,
            'get-settings': { playerName: 'Player', language, offline: true, channel: 'stable' } });
        view.window.LauncherI18n.setLanguage(language);
        await view.clock.advance(0);
        view.id('show24').click();
        await view.clock.advance(0);
        const notice = view.id('game-source-notice').textContent;
        assert.equal(notice, expected[language], language);
        assert.notEqual(notice, bundled[language], language);
        assert.equal(view.id('play').disabled, false, language);
    }
});

test('show24: a runtime from the launcher bundle (test instance) keeps the bundled wording', async () => {
    for (const source of ['launcher', undefined]) {
        const view = open({ 'get-show24': { ready: false, setUp: true, runtimeFresh: true, runtimeFreshSource: source,
            checkingRuntime: false, version: '1.00', updated: false, folder: 'Q:\Show24' } });
        view.window.LauncherI18n.setLanguage('en');
        await view.clock.advance(0);
        view.id('show24').click();
        await view.clock.advance(0);
        assert.equal(view.id('game-source-notice').textContent, 'The bundled runtime will be installed when you press Play.',
            String(source));
    }
});

test('show24: Show 23 with a downloaded set also says downloaded; its bundled runtime keeps the old text', async () => {
    const view = open({ 'get-show23': { setUp: true, runtimeFresh: true, runtimeFreshSource: 'channel', folder: 'Q:\Show23' } });
    view.window.LauncherI18n.setLanguage('en');
    await view.clock.advance(0);
    assert.equal(view.id('game-source-notice').textContent,
        'The downloaded engine and server will be installed when you press Play.');
    const own = open({ 'get-show23': { setUp: true, runtimeFresh: true, runtimeFreshSource: 'launcher', folder: 'Q:\Show23' } });
    own.window.LauncherI18n.setLanguage('en');
    await own.clock.advance(0);
    assert.equal(own.id('game-source-notice').textContent, 'The bundled runtime will be installed when you press Play.');
});
