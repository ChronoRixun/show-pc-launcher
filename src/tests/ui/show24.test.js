const assert = require('node:assert/strict');
const { page, test } = require('./harness');

// The MLB The Show 24 tile as get-games returns it in a test instance (between Show 23 and the fixture):
// its own card and sidebar thumb, folders only in Set up.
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
    art: { card: 'show24-card.png', banner: 'show23-banner.png', thumb: 'show24-thumb.png' },
    features: { cardImport: true, mods: true, unlockAllCards: true, removeCopy: false, versions: false, matchData: false,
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

const show26 = {
    key: 'show26', displayName: 'MLB The Show 26', playableVersion: '01.018.000',
    features: { preview: true }, commands: { status: 'get-show26' }
};

test('Home puts Play first and keeps Show 26 Play offline beside it', async () => {
    const view = open({
        'get-games': [show23, show24, show26],
        'get-show23': { ready: true, setUp: true, installedCopy: true },
        'get-show24': setUpWithoutRuntime,
        'get-show26': { ready: true, setUp: true }
    });
    await view.clock.advance(0);
    for (const [game, order] of [
        ['show23', ['play', 'verify', 'mods', 'game-settings-open', 'game-more']],
        ['show24', ['play', 'verify', 'mods', 'game-settings-open', 'game-more']],
        ['show26', ['play', 'show26-play-offline', 'verify', 'game-settings-open', 'game-more']]
    ]) {
        view.id(game).click();
        await view.clock.advance(0);
        assert.deepEqual(view.id('home-actions').children.filter(el => !el.hidden)
            .map(el => el.id || el.querySelector('button').id), order);
    }
    assert.equal(view.id('show26-play-offline').classList.contains('btn-secondary'), true);
    assert.equal(view.id('play').classList.contains('btn-primary'), true);
    const fresh = open({ 'get-games': [show23, show24, show26], 'get-show23': {} });
    await fresh.clock.advance(0);
    for (const game of ['show23', 'show24', 'show26']) {
        fresh.id(game).click();
        await fresh.clock.advance(0);
        assert.deepEqual(fresh.id('home-actions').children.filter(el => !el.hidden).slice(0, 3).map(el => el.id),
            ['setup-open', 'play', 'verify']);
        assert.equal(fresh.id('play').disabled, true);
    }
});

test('Home and Setup use the selected game’s optional update version', async () => {
    const show20 = {
        ...show24, key: 'show20', displayName: 'MLB The Show 20', updateVersion: '1.08',
        commands: { status: 'get-show20' }
    };
    const view = open({ 'get-games': [show20, show23, show24, show26], 'get-show20': {} });
    await view.clock.advance(0);
    assert.deepEqual(view.id('game-list').children.map(el => el.dataset.game), ['show20', 'show23', 'show24', 'show26']);
    assert.equal(view.id('show23').getAttribute('aria-current'), 'page');
    for (const [game, version] of [['show20', '1.08'], ['show24', '1.21']]) {
        view.id(game).click();
        await view.clock.advance(0);
        assert.equal(view.id('home-before').querySelectorAll('strong')[1].textContent, 'The ' + version + ' update');
        view.id('setup-open').click();
        await view.clock.advance(0);
        assert.match(view.document.querySelector('label[for="update-path"]').textContent,
            new RegExp(version.replace('.', '\\.') + ' update'));
    }
});

test('every tile has a version strip and shows its own update guidance', async () => {
    const view = open({
        'get-games': [show23, show24, show26],
        'get-show24': setUpWithoutRuntime,
        'get-show26': { version: '01.018.000', runtimeVersion: '0.1.4', runtimePath: 'Q:\\Package', ready: true }
    });
    await view.clock.advance(0);
    for (const game of ['show23', 'show24', 'show26']) {
        view.id(game).click();
        await view.clock.advance(0);
        assert.equal(view.id('scorebug').hidden, false);
        assert.equal(view.id('scorebug').querySelector('[data-part="launcher"]'), null);
        assert.equal(view.id('scorebug-status').textContent.length > 0, true);
        assert.equal(view.id('manage-updates').hidden, false);
    }
    assert.equal(view.id('scorebug-game').textContent, '01.018.000');
    assert.equal(view.id('scorebug-runtime').textContent, '0.1.4');
    assert.match(view.id('game-meta').textContent, /Package/);
    assert.doesNotMatch(view.id('game-meta').textContent, /0\.1\.4/);
    view.id('show24').click();
    await view.clock.advance(0);
    assert.equal(view.id('manage-updates').hidden, false);
    view.id('manage-updates').click();
    await view.clock.advance(0);
    assert.equal(view.id('game-settings-page').hidden, false);
    assert.equal(view.document.activeElement, view.id('game-channel-show24'));
});

test('Home overflow exposes setup and removal, and closes on Escape and tile changes', async () => {
    const view = open({ 'get-show23': { ready: true, installedCopy: true }, 'get-show24': setUpWithoutRuntime });
    await view.clock.advance(0);
    const toggle = view.id('game-more');
    assert.equal(toggle.getAttribute('aria-expanded'), 'false');
    toggle.click();
    assert.equal(toggle.getAttribute('aria-expanded'), 'true');
    assert.equal(view.id('game-more-menu').contains(view.id('remove-game-copy')), true);
    assert.equal(view.id('setup-again').textContent, 'Set up again');
    toggle.dispatchEvent(new view.window.KeyboardEvent('keydown', { key: 'Escape', bubbles: true }));
    assert.equal(toggle.getAttribute('aria-expanded'), 'false');
    toggle.click();
    view.id('show24').click();
    await view.clock.advance(0);
    assert.equal(toggle.getAttribute('aria-expanded'), 'false');
    assert.equal(view.id('remove-game-copy').hidden, true);
});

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
    assert.equal(view.id('home-hero').classList.contains('no-banner'), false);
    assert.equal(view.id('cards-panel').hidden, false);
    assert.equal(view.id('cards-download').hidden, true);
    assert.equal(view.id('mods').hidden, false);
    assert.equal(view.id('match-data-open')?.hidden ?? true, true);
    assert.equal(view.id('game-state').textContent, 'Not set up');
    assert.equal(view.sent('get-show24').length >= 1, true);
});

test('show24: the installed server gates both Cards controls and the update notice is localized', async () => {
    const view = open({
        'get-show24': { ...setUpWithoutRuntime, ready: true, runtimeUnavailable: false },
        'get-card-import': (_requests, payload) => payload?.game === 'show24' ? { supported: false } : {}
    });
    await view.clock.advance(0);
    view.id('show24').click();
    await view.clock.advance(0);
    assert.equal(view.id('cards-panel').hidden, false);
    assert.equal(view.id('cards-download').hidden, true);
    assert.equal(view.id('unlock-all-cards-row').hidden, true);
    assert.match(view.id('cards-unavailable').textContent, /next MLB The Show 24 engine and server update/);
    const labels = ['en', 'fr', 'es', 'ru'].map(language => {
        view.window.LauncherI18n.setLanguage(language);
        view.window.LauncherI18n.applyStaticTranslations();
        return view.id('cards-unavailable').textContent;
    });
    assert.equal(new Set(labels).size, 4);
});

test('show24: Cards handles ready, import progress, cancel, completion, network failure and offline', async () => {
    let cards = { supported: true };
    let unlocked = false;
    let offline = false;
    const view = open({
        'get-show24': { ...setUpWithoutRuntime, ready: true, runtimeUnavailable: false },
        'get-settings': (_requests, payload) => ({
            language: 'en', offlineSaved: offline, unlockAllCardsAvailable: true,
            unlockAllCards: payload?.game === 'show24' && unlocked
        }),
        'save-setting': (_requests, payload) => {
            assert.equal(payload.game, 'show24');
            unlocked = payload.value === 'true';
            return true;
        },
        'get-card-import': (_requests, payload) => payload?.game === 'show24' ? cards : {},
        'start-card-import': (_requests, payload) => {
            assert.equal(payload.game, 'show24');
            cards = { supported: true, busy: true, page: 2, total: 3 };
            return 'started';
        },
        'cancel-card-import': (_requests, payload) => {
            assert.equal(payload.game, 'show24');
            cards = { supported: true, result: 'canceled' };
            return true;
        }
    });
    view.window.showMessageBox = async (_title, body) => {
        assert.match(body, /30 minutes or more.*cancel.*continues/i);
        return 1;
    };
    await view.clock.advance(0);
    view.id('show24').click();
    await view.clock.advance(0);
    const start = view.id('import-cards');
    const toggle = view.id('unlock-all-cards');
    assert.equal(view.id('cards-unavailable').hidden, true);
    assert.equal(view.id('cards-download').hidden, false);
    assert.equal(start.disabled, false);
    assert.equal(toggle.disabled, false);
    toggle.checked = true;
    toggle.dispatchEvent(new view.window.Event('change', { bubbles: true }));
    await view.clock.advance(0);
    assert.equal(unlocked && toggle.checked, true);

    start.click();
    await view.clock.advance(0);
    assert.equal(start.disabled, true);
    assert.match(view.id('cards-progress-text').textContent, /Page 2 of 3/);
    assert.equal(view.id('cards-progress').getAttribute('value'), '2');
    assert.equal(view.id('cards-pictures-row').hidden, true);
    cards = { supported: true, busy: true, page: 3, total: 3, pictures: 3, pictureTotal: 8 };
    await view.clock.advance(250);
    assert.equal(view.id('cards-pictures-row').hidden, false);
    assert.match(view.id('cards-pictures-text').textContent, /Card pictures: 3 of 8/);
    assert.equal(view.id('cards-pictures').getAttribute('value'), '3');
    assert.equal(view.id('cards-pictures').getAttribute('max'), '8');
    assert.equal(view.id('cancel-card-import').hidden, false);
    view.id('cancel-card-import').click();
    await view.clock.advance(250);
    assert.match(view.id('cards-result').textContent, /canceled/i);
    assert.equal(view.id('cards-pictures-row').hidden, true);

    start.click();
    await view.clock.advance(0);
    cards = { supported: true, result: 'complete', cards: 42, date: '2026-12-02' };
    await view.clock.advance(250);
    assert.match(view.id('cards-status').textContent, /42/);
    assert.equal(start.disabled, false);

    start.click();
    await view.clock.advance(0);
    cards = { supported: true, result: 'network', log: 'Q:/Show24/card-import.log' };
    await view.clock.advance(250);
    assert.match(view.id('cards-result').textContent, /connection failed/i);

    // The cards are complete, only pictures are missing: no word about the connection, and a button for the rest.
    start.click();
    await view.clock.advance(0);
    cards = { supported: true, result: 'picturesMissing', cards: 3152, date: '2026-12-24', missingPictures: 1301,
        log: 'Q:/Show24/card-import.log' };
    await view.clock.advance(250);
    const missing = view.id('cards-result').textContent;
    assert.match(missing, /cards are ready to use.*still missing: 1,301/i);
    assert.doesNotMatch(missing, /connection|failed|\{\{/i);
    assert.match(view.id('cards-status').textContent, /3,152/);
    assert.equal(start.textContent, 'Download the missing pictures');
    assert.equal(start.disabled, false);
    // Still known after a restart, when there is no result.
    cards = { supported: true, cards: 3152, date: '2026-12-24', missingPictures: 1301 };
    view.id('show23').click();
    await view.clock.advance(0);
    view.id('show24').click();
    await view.clock.advance(0);
    assert.match(view.id('cards-result').textContent, /cards are ready to use/i);
    // While it runs and once it is complete, the button has its usual name again.
    start.click();
    await view.clock.advance(0);
    cards = { supported: true, busy: true, cards: 3152, date: '2026-12-24', missingPictures: 1301, pictures: 3, pictureTotal: 1301 };
    await view.clock.advance(250);
    assert.equal(view.id('cards-result').hidden, true);
    cards = { supported: true, result: 'complete', cards: 3152, date: '2026-12-24' };
    await view.clock.advance(250);
    assert.equal(view.id('cards-result').hidden, true);
    assert.equal(start.textContent, 'Download special cards');

    offline = true;
    cards = { supported: true, blocked: 'offline' };
    view.id('show23').click();
    await view.clock.advance(0);
    assert.equal(toggle.checked, false);
    view.id('show24').click();
    await view.clock.advance(0);
    assert.equal(start.disabled, true);
    assert.match(view.id('cards-blocked').textContent, /offline/i);
    assert.equal(toggle.checked, true);
    assert.equal(toggle.disabled, false);
});

test('show24: Mods shows pack errors and explains when the installed engine needs an update', async () => {
    let supported = false;
    const view = open({ 'get-mods': () => ({ installed: true, supported, mods: [
        { name: 'Broken Pack', enabled: true, error: 'pack.json contains an unsafe path.' }
    ] }) });
    await view.clock.advance(0);
    view.id('show24').click();
    await view.clock.advance(0);
    assert.equal(view.id('mods').hidden, false);
    view.id('mods').click();
    await view.clock.advance(0);
    assert.equal(view.sent('get-mods').at(-1).payload.game, 'show24');
    const panel = view.id('show24-mods-panel');
    assert.match(panel.innerHTML, /pack\.json contains an unsafe path/);
    assert.match(panel.textContent, /Mods need a newer game engine and server.*Settings.*Updates/s);
    supported = true;
    await view.window.ModsView.render('show24');
    assert.doesNotMatch(panel.textContent, /Mods need a newer/);
    assert.match(panel.textContent, /Packs lower in the list take priority/);
});

test('show24: Mods shows automatic mapping counts and no-op notices in all languages', async () => {
    const view = open({ 'get-mods': { installed: true, supported: true, mods: [
        { name: 'Mapped Pack', enabled: true, files: 4, autoMapped: 2 },
        { name: 'Metadata Only', enabled: true, files: 1, noOp: true },
        { name: 'All missing', enabled: true, files: 5, noOp: true, missingDestinationCount: 4,
            missingDestinations: ['UI/FRONTEND/FRONTEND.LANG_EN', 'Part B', 'Part C'] },
        { name: 'Mixed', enabled: true, files: 3, missingDestinationCount: 1, missingDestinations: ['New file'] },
        { name: 'All matched', enabled: true, files: 2 }
    ] } });
    await view.clock.advance(0);
    view.id('show24').click();
    await view.clock.advance(0);
    view.id('mods').click();
    await view.clock.advance(0);
    const labels = [
        ['en', '2 files mapped automatically', 'This pack doesn’t replace any game files.',
            'Adds 4 files the game doesn’t have', 'Other missing paths: 1'],
        ['fr', 'Fichiers associés automatiquement : 2', 'Ce pack ne remplace aucun fichier du jeu.',
            'Ajoute 4 fichiers absents du jeu', 'Autres chemins introuvables : 1'],
        ['es', 'Archivos asignados automáticamente: 2', 'Este paquete no reemplaza ningún archivo del juego.',
            'Añade 4 archivos que el juego no tiene', 'Otras rutas que no se encontraron: 1'],
        ['ru', 'Автоматически сопоставлено файлов: 2', 'Этот набор не заменяет файлы игры.',
            'Добавляет файлов, которых нет в игре: 4', 'Других отсутствующих путей: 1']
    ];
    for (const [language, count, notice, missing, more] of labels) {
        view.window.LauncherI18n.setLanguage(language);
        await view.window.ModsView.render('show24');
        const panel = view.id('show24-mods-panel');
        assert.ok(panel.textContent.includes(count), panel.textContent);
        assert.ok(panel.textContent.includes(notice), panel.textContent);
        assert.match(panel.textContent, /PS4\/\.\.\./);
        const all = panel.querySelector('[data-name="All missing"]').textContent;
        // A pack that only adds files gets the quiet line, folded, not the "replaces nothing" notice.
        assert.ok(all.includes('UI/FRONTEND/FRONTEND.LANG_EN') && all.includes(missing) &&
            all.includes(more) && !all.includes(notice), all);
        assert.equal(panel.querySelector('[data-name="All missing"] details.mod-adds').open, false);
        const mixed = panel.querySelector('[data-name="Mixed"]').textContent;
        assert.ok(mixed.includes('New file') && !mixed.includes(missing) && !mixed.includes(notice), mixed);
        const matched = panel.querySelector('[data-name="All matched"]').textContent;
        assert.ok(!matched.includes(missing) && !matched.includes(notice), matched);
    }
});

test('Mods shows each game’s roster warning on enabled packs in all languages', async () => {
    const view = open({ 'get-mods': { installed: true, supported: true, mods: [
        { name: 'One roster', enabled: true, files: 1, rosterWarning: true },
        { name: 'Disabled roster', enabled: false, files: 1, rosterWarning: true },
        { name: 'Both rosters', enabled: true, files: 2 }
    ] } });
    await view.clock.advance(0);
    view.id('show24').click();
    await view.clock.advance(0);
    view.id('mods').click();
    await view.clock.advance(0);
    const notices = [
        ['en', /Exhibition and new Franchises/, /when you load the Live Roster/],
        ['fr', /matchs d’exhibition.*nouvelles franchises/, /chargez l’effectif en direct/],
        ['es', /partidos de exhibición.*franquicias nuevas/, /cargas la plantilla en vivo/],
        ['ru', /выставочные матчи.*новые франшизы/i, /загрузке актуального состава/]
    ];
    for (const [language, show23Notice, show24Notice] of notices) {
        view.window.LauncherI18n.setLanguage(language);
        for (const [game, notice] of [['show23', show23Notice], ['show24', show24Notice]]) {
            await view.window.ModsView.render(game);
            const panel = view.id(`${game}-mods-panel`);
            assert.match(panel.querySelector('[data-name="One roster"]').textContent, notice);
            assert.doesNotMatch(panel.querySelector('[data-name="Disabled roster"]').textContent, notice);
            assert.doesNotMatch(panel.querySelector('[data-name="Both rosters"]').textContent, notice);
        }
    }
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
    view.id('game-more').click();
    view.id('setup-again').click();
    await view.clock.advance(0);
    assert.equal(view.id('base-kind').hidden, false, 'Show 23 still offers packages');
    assert.equal(view.id('update-package').hidden, false);
});

test('show24: offline Home explains how to get the engine and server and keeps Play off', async () => {
    const view = open({ 'get-show24': setUpWithoutRuntime });
    await view.clock.advance(0);
    view.id('show24').click();
    await view.clock.advance(0);
    assert.equal(view.id('game-state').textContent, 'Game set up');
    assert.equal(view.id('game-source-notice').hidden, false);
    assert.match(view.id('game-source-notice').textContent,
        /Connect to the internet to download the engine and local server for MLB The Show 24[.]/);
    assert.equal(view.id('home-runtime-action').hidden, true);
    assert.equal(view.id('play').disabled, true);
    assert.equal(view.id('repair-runtime').hidden, true);
    // The recorded 1.21 update is not what Play runs: the page names the 1.00 base.
    assert.match(view.id('game-meta').textContent, /^Game 1\.00Q:/);
    assert.match(view.id('game-source-notice').textContent, /1\.21 update found; Play runs 1\.00/);
    view.id('play').click();
    await view.clock.advance(0);
    assert.equal(view.sent('play-show24').length, 0);
});

test('show24: Show 23 keeps its version line; Show 24 without an update shows 1.00', async () => {
    const view = open({ 'get-show23': { ready: true, setUp: true, version: '1.21', updated: true, folder: 'Q:\\Show23' },
        'get-show24': { ...setUpWithoutRuntime, version: '1.00', updated: false } });
    await view.clock.advance(0);
    assert.match(view.id('game-meta').textContent, /^Game 1\.21/, 'Show 23 keeps the recorded game version');
    view.id('show24').click();
    await view.clock.advance(0);
    assert.match(view.id('game-meta').textContent, /^Game 1\.00(?! \()/);
});

test('show24: Updates has a Show 24 engine and server row that never claims a launcher runtime', async () => {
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
    const rows = view.id('game-channels').querySelectorAll('.game-group');
    assert.deepEqual(rows.map(row => row.dataset.gameGroup), ['show23', 'show24'], 'no row for the fixture');
    assert.equal(view.id('game-channel-version-show24').textContent, 'Engine and server —');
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

test('game update groups follow the descriptors and omit the fixture', async () => {
    const view = open({
        'get-games': [show23, show24, show26, fixture],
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
    assert.deepEqual(groups.map(group => group.getAttribute('aria-labelledby').replace('game-group-', '')), ['show23', 'show24']);
    assert.equal(view.id('settings-launcher').querySelector('table'), null);
    assert.equal(view.id('launcher-installed-version').textContent, 'Launcher version 1.0.0');
    assert.equal(groups[0].contains(view.id('settings-update-runtime-show23')), true);
    assert.equal(groups[1].contains(view.id('settings-update-runtime-show24')), true);
    assert.equal(view.id('settings-update-runtime-show24').hidden, true);
    assert.equal(view.id('settings-rollback-runtime-show24').hidden, true);
    assert.equal(groups[1].querySelector('label').getAttribute('for'), 'game-channel-show24');
    for (const language of ['fr', 'es', 'ru']) {
        view.window.LauncherI18n.setLanguage(language);
        view.window.GameChannelView.render();
        const label = view.id('game-channel-version-show24').textContent.replace(/ —$/, '');
        assert.ok(label && !label.includes('{{') && label !== 'gameChannel.name' && label !== 'Engine and server', language);
        assert.equal(view.id('game-group-show24').textContent, 'MLB The Show 24', 'game names are not translated');
    }
    view.window.LauncherI18n.setLanguage('en');
});

test('Show 24 update and restore actions send the selected version to its own runtime command', async () => {
    let installed = '0.1.2';
    const view = open({
        'get-show24': () => ({
            ready: true, setUp: true, version: '1.00',
            ...(installed === '0.1.2' ? { runtimeUpdateVersion: '0.1.3' } : { runtimeRollbackVersion: '0.1.2' })
        }),
        'get-game-channel': (_requests, { game }) => ({ installed: game === 'show24' ? installed : '0.2.9' }),
        'change-show24-runtime': (_requests, { version }) => {
            installed = version;
            return true;
        },
        'get-show24-runtime-repair': { success: true, busy: false }
    });
    view.window.showMessageBox = async () => 1;
    await view.clock.advance(0);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    const update = view.id('settings-update-runtime-show24');
    const restore = view.id('settings-rollback-runtime-show24');
    assert.equal(update.hidden, false);
    assert.equal(restore.hidden, true);
    update.click();
    await view.clock.advance(0);
    assert.match(view.id('game-channel-version-show24').textContent, /0\.1\.3/);
    assert.equal(update.hidden, true);
    assert.equal(restore.hidden, false);
    restore.click();
    await view.clock.advance(0);
    assert.match(view.id('game-channel-version-show24').textContent, /0\.1\.2/);
    assert.deepEqual(view.sent('change-show24-runtime').map(({ payload }) => [payload.operation, payload.version]),
        [['update', '0.1.3'], ['rollback', '0.1.2']]);
    assert.equal(view.sent('change-runtime').length, 0);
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
        assert.ok(notice.startsWith(expected[language]), language);
        assert.ok(!notice.startsWith(bundled[language]), language);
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
