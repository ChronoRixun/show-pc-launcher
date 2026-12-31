const assert = require('node:assert/strict');
const { page, test } = require('./harness');

// A reduced list with Show 23 and the synthetic fixture.
const show23 = {
    key: 'show23', displayName: 'MLB The Show 23', titleId: 'CUSA35521', state: 'setUp',
    art: { card: 'show23-card.png', banner: 'show23-banner.png', thumb: 'show23-thumb.png' },
    features: { cardImport: true, mods: true, unlockAllCards: true, removeCopy: true, versions: true, matchData: true },
    commands: {
        status: 'get-show23', setup: 'setup-show23', setupStatus: 'get-setup-inputs', cancelSetup: 'cancel-setup',
        play: 'play-show23', playStatus: 'get-play', stopPlay: 'stop-play', verify: 'verify-show23',
        verifyStatus: 'get-verify', repair: 'repair-runtime', changeRuntime: 'change-runtime', runtimeStatus: 'get-runtime-repair'
    }
};
const fixture = {
    key: 'fixture', displayName: 'Fixture', titleId: 'TEST00000', state: 'notSetUp',
    art: { card: '', banner: '' },
    features: { cardImport: false, mods: false, unlockAllCards: false, removeCopy: false, versions: false, matchData: false },
    commands: {
        status: 'get-fixture', setup: 'setup-fixture', setupStatus: 'get-fixture-setup', cancelSetup: 'cancel-fixture-setup',
        play: 'play-fixture', playStatus: 'get-fixture-play', stopPlay: 'stop-fixture-play', verify: 'verify-fixture',
        verifyStatus: 'get-fixture-verify', repair: 'repair-fixture-runtime', changeRuntime: 'change-fixture-runtime',
        runtimeStatus: 'get-fixture-runtime-repair'
    }
};
const ready = folder => ({ ready: true, setUp: true, version: '1.00', folder });

function open(overrides = {}, extraScripts = []) {
    const requests = [];
    const replies = {
        'get-settings': { playerName: 'Player', language: 'en', offline: true, channel: 'stable' },
        'get-launcher-update': { enabled: false },
        'get-games': [show23, fixture],
        'get-show23': ready('Q:\\Fixture\\Show23'),
        'get-fixture': ready('Q:\\Fixture\\fixture-install'),
        'get-play': { phase: 'idle' },
        'get-fixture-play': { phase: 'idle' },
        'browse-folder': 'Q:\\Fixture\\Chosen',
        ...overrides
    };
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/mods-view.js', 'app/launcher-update.js', ...extraScripts, 'app/main.js'],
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

// A fake play session: Play starts it, Stop ends it, the status command reports it.
function session() {
    const play = { started: 0, stopped: false };
    play.start = () => { play.started++; return true; };
    play.stop = () => { play.stopped = true; return true; };
    play.status = () => play.stopped ? { phase: 'idle', result: 'stopped' } : play.started ? { phase: 'playing' } : { phase: 'idle' };
    return play;
}

function show26Page(wine, status = {}, otherGames = []) {
    const preview = {
        key: 'show26', displayName: 'MLB The Show 26', wine, features: { preview: true },
        commands: { status: 'get-show26', play: 'play-show26', playStatus: 'get-show26-play', setup: 'setup-show26' }
    };
    return open({ 'get-games': [preview, ...otherGames], 'get-show26': status, 'get-show26-play': { phase: 'idle' } });
}

test('console tag: every game shows the one its own data names, and none without it', async () => {
    const games = [['show20', 'PS4'], ['show26', 'PS5'], ['newGame', undefined]].map(([key, console]) => ({
        key, displayName: 'Game ' + key, ...(console ? { console } : {})
    }));
    const { id, clock } = open({ 'get-games': games });
    await clock.advance(0);
    for (const game of games) {
        const tag = id(game.key).querySelector('.console-tag');
        assert.equal(tag ? tag.textContent : undefined, game.console);
        id(game.key).click();
        await clock.advance(0);
        assert.equal(id('game-console').hidden, !game.console);
        assert.equal(id('game-console').textContent, game.console || '');
    }
});

test('a PS4 game that is not set up says which copy it needs, in every language', async () => {
    const { id, clock, window } = open({ 'get-games': [{ key: 'show20', displayName: 'MLB The Show 20', console: 'PS4' }] });
    await clock.advance(0);
    assert.equal(id('game-meta').textContent, 'Choose your unpacked PS4 game folder and where to save launcher files.');
    for (const language of ['en', 'fr', 'es', 'ru']) {
        window.LauncherI18n.setLanguage(language);
        assert.match(window.LauncherI18n.t('game.intro'), /PS4/);
    }
});

test('portable external installs name the folder, even when missing', async () => {
    const folder = 'R:\\Games with spaces\\Árbol\\日本語\\Install';
    for (const [language, label] of [
        ['en', 'This game uses:'], ['fr', 'Ce jeu utilise :'], ['es', 'Este juego usa:'], ['ru', 'Эта игра использует:']
    ]) {
        const { id, clock } = open({
            'get-settings': { portable: true, language },
            'get-show23': { ...ready(folder), externalFolder: folder }
        });
        await clock.advance(0);
        assert.equal(id('game-meta').querySelector('.mono').textContent, label + ' ' + folder);
        id('fixture').click();
        await clock.advance(0);
        assert.equal(id('game-meta').querySelector('.mono').textContent, 'Q:\\Fixture\\fixture-install');
    }

    const missing = open({ 'get-settings': { portable: true }, 'get-show23': { externalFolder: folder } });
    await missing.clock.advance(0);
    assert.equal(missing.id('game-meta').textContent, 'This game uses: ' + folder);
    assert.equal(missing.id('play').disabled, true);
});

test('a nonportable install and Show 26 keep the bare path', async () => {
    const folder = 'Q:\\Fixture\\Install';
    const status = { ...ready(folder), externalFolder: folder };
    const preview = { ...fixture, key: 'show26', features: { preview: true }, commands: { status: 'get-show26' } };
    for (const view of [
        open({ 'get-show23': status }),
        open({ 'get-settings': { portable: true }, 'get-games': [preview], 'get-show26': status })
    ]) {
        await view.clock.advance(0);
        assert.equal(view.id('game-meta').querySelector('.mono').textContent, folder);
    }
});

test('moving a launcher shows only the affected game, including a missing folder, in all languages', async () => {
    const folder = 'Q:\\Old\\Install';
    const localFolder = 'R:\\New\\Install';
    for (const [language, inUse, gone, choose, keep, use] of [
        ["en", "The launcher was moved or copied. This game still uses the folder {}, and your saves are in there.", "The launcher was moved or copied, and this game's folder isn't there any more: {}", "Choose folder", "Keep this folder", "Use"],
        ["fr", "Le lanceur a été déplacé ou copié. Ce jeu utilise toujours le dossier {}, et vos sauvegardes s'y trouvent.", "Le lanceur a été déplacé ou copié, et le dossier de ce jeu n'est plus là : {}", "Choisir un dossier", "Garder ce dossier", "Utiliser"],
        ["es", "El iniciador se ha movido o copiado. Este juego sigue usando la carpeta {}, y ahí están tus partidas guardadas.", "El iniciador se ha movido o copiado, y la carpeta de este juego ya no está: {}", "Elegir carpeta", "Mantener esta carpeta", "Usar"],
        ["ru", "Лаунчер был перемещён или скопирован. Эта игра по-прежнему использует папку {}, там же лежат ваши сохранения.", "Лаунчер был перемещён или скопирован, а папки этой игры больше нет: {}", "Выбрать папку", "Оставить эту папку", "Использовать"]
    ]) {
        let game = ready(folder);
        const { id, clock } = open({ 'get-settings': { language }, 'get-show23': () => game });
        await clock.advance(0);
        assert.equal(id('moved-install').hidden, true);
        game = { ...game, movedFolder: folder, localFolder };
        id('fixture').click();
        await clock.advance(0);
        id('show23').click();
        await clock.advance(0);
        assert.equal(id('moved-install').hidden, false);
        assert.equal(id('moved-folder').textContent, inUse.replace('{}', folder));
        assert.equal(id('choose-install').textContent, choose);
        assert.equal(id('keep-install').textContent, keep);
        assert.equal(id('use-install').textContent, use + ' ' + localFolder);
        assert.equal(id('play').disabled, false);
        id('fixture').click();
        await clock.advance(0);
        assert.equal(id('moved-install').hidden, true);
        game = { folder, movedFolder: folder, folderMissing: true };
        id('show23').click();
        await clock.advance(0);
        assert.equal(id('moved-folder').textContent, gone.replace('{}', folder));
        assert.equal(id('use-install').hidden, true);
        assert.equal(id('choose-install').disabled, false);
    }
});

test('moved launcher keeps or switches only on success and stays quiet on reopening', async () => {
    const folder = 'Q:\\Old\\Install', localFolder = 'R:\\New\\Install';
    for (const action of ['keep-install', 'use-install', 'choose-install']) {
        let game = { ...ready(folder), movedFolder: folder, localFolder, externalFolder: folder };
        const { id, clock, sent } = open({
            'get-settings': { portable: true },
            'get-show23': () => game,
            'choose-install': (_, { chosen }) => {
                game = ready(chosen || folder);
                if (chosen !== localFolder) game.externalFolder = game.folder;
                return 'ok';
            }
        });
        await clock.advance(0);
        assert.equal(id('game-meta').querySelector('.mono').textContent, folder);
        id(action).click();
        await clock.advance(0);
        const chosen = action === 'keep-install' ? '' : action === 'use-install' ? localFolder : 'Q:\\Fixture\\Chosen';
        assert.deepEqual({ ...sent('choose-install')[0].payload }, { game: 'show23', folder, chosen });
        assert.equal(id('moved-install').hidden, true);
        id('fixture').click();
        await clock.advance(0);
        id('show23').click();
        await clock.advance(0);
        assert.equal(id('moved-install').hidden, true);
        const expected = chosen === localFolder ? localFolder : 'This game uses: ' + (chosen || folder);
        assert.equal(id('game-meta').querySelector('.mono').textContent, expected);
    }
});

test('copied package verification polls without blocking close, a second choice or Play cannot start', async () => {
    const folder = 'Q:\\Old', localFolder = 'R:\\Copy';
    for (const outcome of ['ok', 'invalid', 'close']) {
        let game = { ...ready(folder), movedFolder: folder, localFolder };
        let busy = true;
        const view = open({
            'get-show23': () => game,
            'choose-install': 'verifying',
            'get-verify': () => {
                if (!busy && outcome === 'ok') game = ready(localFolder);
                return { busy, message: busy ? '' : outcome };
            },
            'get-close-work': () => ({ verify: busy })
        });
        const { id, sent, clock } = view;
        await clock.advance(0);
        id('use-install').click();
        await clock.advance(1100);
        assert.equal(sent('get-verify').length, 2);
        assert.equal(id('game-state').textContent, 'Verifying');
        assert.equal(id('game-status').textContent, view.window.LauncherI18n.t('game.verifying'));
        for (const name of ['use-install', 'choose-install', 'keep-install', 'play', 'verify']) {
            assert.equal(id(name).disabled, true, name);
            id(name).click();
        }
        await clock.advance(0);
        assert.equal(sent('choose-install').length, 1);
        assert.equal(sent('play-show23').length + sent('verify-show23').length, 0);
        if (outcome === 'close') {
            view.window.showMessageBox = async (_, body) => {
                assert.match(body, /Verify Files will stop/);
                return 1;
            };
            await view.window.requestLauncherClose();
            assert.equal(sent('close')[0].payload.confirmed, true);
            assert.equal(game.folder, folder);
            continue;
        }
        busy = false;
        await clock.advance(500);
        assert.equal(id('game-status').hidden, true);
        assert.equal(id('play').disabled, false);
        assert.equal(id('moved-install').hidden, outcome === 'ok');
        assert.equal(id('game-meta').querySelector('.mono').textContent, outcome === 'ok' ? localFolder : folder);
        if (outcome === 'invalid') assert.equal(view.toasts.at(-1)[0], view.window.LauncherI18n.t('game.invalidInstall'));
    }
});

test('choosing a complete install with a missing game source offers Set up again', async () => {
    const folder = 'Q:\\Old\\Install';
    let game = { folder, movedFolder: folder, folderMissing: true };
    const { id, clock } = open({
        'get-show23': () => game,
        'choose-install': (_, { chosen }) => {
            game = { folder: chosen, gameMissing: true, sourcePath: 'Q:\\Missing source' };
            return 'ok';
        }
    });
    await clock.advance(0);
    id('choose-install').click();
    await clock.advance(0);
    assert.equal(id('moved-install').hidden, true);
    assert.equal(id('setup-open').textContent, 'Set up again');
    assert.ok(id('game-source-notice').textContent.includes(game.sourcePath));
    assert.equal(id('play').disabled, true);
});

test('wrong game, unfinished folder, busy launcher and cancelled picker preserve the notice', async () => {
    const folder = 'Q:\\Old\\Install';
    let chosen = '';
    const { id, clock, sent, toasts, window } = open({
        'get-show23': { ...ready(folder), movedFolder: folder },
        'browse-folder': () => chosen,
        'choose-install': () => chosen === 'busy' ? 'busy' : 'invalid'
    });
    await clock.advance(0);
    id('choose-install').click();
    await clock.advance(0);
    assert.equal(sent('choose-install').length, 0);
    for (chosen of ['Q:\\Other game', 'Q:\\Unfinished', 'busy']) {
        id('choose-install').click();
        await clock.advance(0);
        assert.equal(id('moved-install').hidden, false);
        assert.equal(toasts.at(-1)[0], window.LauncherI18n.t(chosen === 'busy' ? 'play.busy' : 'game.invalidInstall'));
    }
});

test('about: the final Home panel follows the selected record and sends keys only', async () => {
    const games = ['show20', 'show21', 'show22', 'show23', 'show24', 'show24intl', 'show26', 'newGame'].map(key => ({
        key, displayName: 'Game ' + key, author: key === 'newGame' ? 'Another author' : 'ChronoRixun',
        ...(key === 'newGame' ? {} : key === 'show26' ? { base: 'AnyKyty', baseAuthor: 'simnJS' }
            : { base: 'mlb_pc', baseAuthor: 'victorgbd' })
    }));
    const { id, clock, sent, document } = open({ 'get-games': [
        ...games, fixture, { key: 'outside', author: 'Author', ownAboutPanel: true }
    ] });
    await clock.advance(0);
    const panel = id('about-port');
    assert.equal(panel.parentNode, document.querySelector('.home-details'));
    assert.equal(panel.parentNode.children.slice(-1)[0], panel);
    for (const game of games) {
        id(game.key).click();
        await clock.advance(0);
        assert.equal(panel.hidden, false);
        assert.equal(id('about-author').textContent, game.displayName + ' for PC is made by ' + game.author + '.');
        assert.equal(id('about-base').hidden, !game.base);
        if (!game.base) assert.equal(id('about-base').textContent, '');
        if (game.base) {
            assert.equal(id('about-base').textContent, 'The engine is based on ' + game.base + ' by ' + game.baseAuthor + '.');
            const link = id('about-base').querySelector('button');
            assert.equal(link.textContent, game.base);
            link.click();
            await clock.advance(0);
            assert.deepEqual({ ...sent('open-project').at(-1).payload }, { game: game.key, base: true });
        }
        const star = id('about-star');
        assert.equal(star.querySelector('use').getAttribute('href'), '#icon-star');
        assert.equal(star.querySelector('svg').parentNode, star.querySelector('button').parentNode);
        star.querySelector('button').click();
        await clock.advance(0);
        assert.deepEqual({ ...sent('open-project').at(-1).payload }, { game: game.key, base: false });
    }
    for (const key of ['fixture', 'outside']) {
        id(key).click();
        await clock.advance(0);
        assert.equal(panel.hidden, true);
    }
});

test('about: controller and keyboard reach the base and project in order, then Support has its own link', async () => {
    const { id, clock, window, document, sent } = open({ 'get-games': [
        { ...show23, key: 'show24', author: 'ChronoRixun', base: 'mlb_pc', baseAuthor: 'victorgbd' }
    ] });
    await clock.advance(0);
    const nav = window.FocusNav;
    const base = id('about-base').querySelector('button');
    const star = id('about-star').querySelector('button');
    const launcher = id('launcher-star').querySelector('button');
    const order = [id('manage-updates'), base, star, id('open-community'), launcher];
    nav.setRectSource(element => {
        const top = order.indexOf(element) * 40;
        return { left: 200, right: 320, top, bottom: top + 30, width: 120, height: 30 };
    });
    id('manage-updates').focus();
    nav.press('ArrowDown');
    assert.equal(document.activeElement, base);
    nav.press('ArrowDown');
    assert.equal(document.activeElement, star);
    nav.press('Enter');
    await clock.advance(0);
    assert.deepEqual({ ...sent('open-project').at(-1).payload }, { game: 'show24', base: false });
    id('support').click();
    await clock.advance(0);
    assert.equal(id('launcher-star').parentNode, id('open-community').closest('.panel'));
    id('open-community').focus();
    nav.press('ArrowDown', 'key');
    assert.equal(document.activeElement, launcher);
    nav.press('Enter');
    await clock.advance(0);
    assert.deepEqual({ ...sent('open-project').at(-1).payload }, { game: 'launcher', base: false });
});

test('about: external panels can supply their own star action', async () => {
    const { window, document, clock } = open();
    await clock.advance(0);
    const line = document.createElement('p');
    let calls = 0;
    window.paintStarLine(line, () => ++calls);
    assert.equal(line.textContent, 'Enjoying it? A star helps other players find it.  Star it on GitHub');
    line.querySelector('button').click();
    assert.equal(calls, 1);
});

test('about: all four languages translate both lines, credits and heading', async () => {
    const expected = {
        en: ["About this port", "MLB The Show 24 for PC is made by ChronoRixun.", "The engine is based on mlb_pc by victorgbd.", "Enjoying it? A star helps other players find it.", "Star it on GitHub", "Enjoying the launcher? A star helps other players find it."],
        fr: ["À propos de ce portage", "MLB The Show 24 pour PC est réalisé par ChronoRixun.", "Le moteur est basé sur mlb_pc de victorgbd.", "Il vous plaît ? Une étoile aide les autres joueurs à le trouver.", "Donner une étoile sur GitHub", "Le lanceur vous plaît ? Une étoile aide les autres joueurs à le trouver."],
        es: ["Acerca de este port", "MLB The Show 24 para PC es obra de ChronoRixun.", "El motor se basa en mlb_pc, de victorgbd.", "¿Te gusta? Una estrella ayuda a que otros jugadores lo encuentren.", "Ponle una estrella en GitHub", "¿Te gusta el iniciador? Una estrella ayuda a que otros jugadores lo encuentren."],
        ru: ["Об этом порте", "MLB The Show 24 для ПК — работа ChronoRixun.", "Движок основан на mlb_pc от victorgbd.", "Нравится? Ваша звезда поможет другим игрокам найти игру.", "Поставить звезду на GitHub", "Нравится лаунчер? Ваша звезда поможет другим игрокам его найти."],
    };
    for (const [language, strings] of Object.entries(expected)) {
        const { id, clock } = open({
            'get-settings': { language },
            'get-games': [{ key: 'show24', displayName: 'MLB The Show 24', author: 'ChronoRixun',
                base: 'mlb_pc', baseAuthor: 'victorgbd' }]
        });
        await clock.advance(0);
        assert.deepEqual([
            id('about-port-title').textContent, id('about-author').textContent, id('about-base').textContent,
            id('about-star').querySelector('span').textContent, id('about-star').querySelector('button').textContent,
            id('launcher-star').querySelector('span').textContent
        ], strings);
        assert.equal(id('launcher-star').querySelector('button').textContent, strings[4]);
    }
});

test('Wine replaces Show 26 setup with a Windows only notice', async () => {
    const view = show26Page(true);
    await view.clock.advance(0);
    assert.equal(view.id('game-meta').textContent, 'MLB The Show 26 is Windows only.');
    assert.equal(view.id('setup-open').disabled, true);
    assert.equal(view.id('play').disabled, true);
    assert.equal(view.id('verify').disabled, true);
    view.document.dispatchEvent(new view.window.CustomEvent('show26-package-setup', { detail: { version: '1.0.0' } }));
    await view.clock.advance(0);
    assert.equal(view.id('setup').hidden, true);
    assert.equal(view.id('game-page').hidden, false);
});

test('Wine disables Show 26 replay and setup again but leaves Show 23 playable', async () => {
    const view = show26Page(true, ready('Q:\\Fixture\\Show26'), [show23]);
    await view.clock.advance(0);
    view.id('show26').click();
    await view.clock.advance(0);
    assert.equal(view.id('play').disabled, true);
    assert.equal(view.id('show26-play-offline').disabled, true);
    assert.equal(view.id('setup-again').disabled, true);
    assert.equal(view.id('game-meta').textContent, 'MLB The Show 26 is Windows only.');
    view.id('show23').click();
    await view.clock.advance(0);
    assert.equal(view.id('play').disabled, false);
    assert.equal(view.id('setup-again').disabled, false);
    assert.doesNotMatch(view.id('game-meta').textContent, /Windows only/);
});

test('Show 26 keeps setup and play without Wine', async () => {
    const fresh = show26Page();
    await fresh.clock.advance(0);
    assert.equal(fresh.id('setup-open').disabled, false);
    assert.match(fresh.id('game-meta').textContent, /Set up MLB The Show 26/);
    const installed = show26Page(false, ready('Q:\\Fixture\\Show26'));
    await installed.clock.advance(0);
    assert.equal(installed.id('setup-again').disabled, false);
    assert.equal(installed.id('play').disabled, false);
});

test('Wine notice is translated in every Show 26 language', async () => {
    const view = show26Page(true);
    await view.clock.advance(0);
    const i18n = view.window.LauncherI18n;
    const english = i18n.t('show26.windowsOnly');
    for (const language of ['fr', 'es', 'ru']) {
        i18n.setLanguage(language);
        const notice = i18n.t('show26.windowsOnly');
        assert.match(notice, /MLB The Show 26.*Windows/, language);
        assert.notEqual(notice, english, language);
    }
});

test('games: the list uses descriptor order and the selected game’s art', async () => {
    const view = open();
    await view.clock.advance(0);
    const buttons = view.id('game-list').querySelectorAll('[data-game]');
    assert.deepEqual(buttons.map(button => button.dataset.game), ['show23', 'fixture']);
    assert.equal(buttons[0].textContent, 'MLB The Show 23');
    assert.equal(buttons[0].querySelector('img').getAttribute('src'), './assets/img/show23-thumb.png');
    assert.equal(buttons[0].querySelector('img').getAttribute('srcset'), './assets/img/show23-thumb-2x.png 2x');
    assert.equal(buttons[1].querySelector('img'), null, 'no art: a neutral thumb');
    assert.equal(buttons[1].querySelector('.nav-thumb-blank').textContent, 'F');
    assert.equal(view.id('games-caption').textContent, 'Games');
    assert.equal(buttons[0].classList.contains('active'), true);
    assert.equal(view.id('hero-title').textContent, 'MLB The Show 23');
    assert.equal(view.id('hero-card').hidden, false);
    assert.equal(view.id('hero-card-blank').hidden, true);
    assert.match(view.id('home-hero').style.backgroundImage, /show23-banner\.png.*show23-banner-2x\.png/);
    assert.equal(view.sent('get-show23').length >= 1 && view.sent('get-fixture').length >= 1, true, 'each tile reads its own state');
});

test('games: playing the default tile remembers it without a sidebar click', async () => {
    const settings = { playerName: 'Player', offline: true };
    const backend = {
        'get-settings': () => ({ ...settings }),
        'save-setting': (_, { key, value }) => { settings[key] = value; return true; },
        'play-show23': true
    };
    const view = open(backend);
    await view.clock.advance(0);
    assert.equal(settings.lastGame, undefined);
    view.id('play').click();
    await view.clock.advance(0);
    assert.equal(settings.lastGame, 'show23');
    const reopened = open({ ...backend, 'get-games': [
        { key: 'show20', state: 'setUp', commands: { status: 'get-show20' } }, show23, fixture
    ] });
    await reopened.clock.advance(0);
    assert.equal(reopened.id('home-hero').dataset.game, 'show23');
});

test('games: a tile with a card but no thumb shows the card in the sidebar', async () => {
    const view = open({ 'get-games': [show23, { ...fixture, art: { card: 'fixture-card.png', banner: '' } }] });
    await view.clock.advance(0);
    const thumb = view.id('game-list').querySelector('[data-game="fixture"] img');
    assert.equal(thumb.getAttribute('src'), './assets/img/fixture-card.png');
    assert.equal(thumb.getAttribute('srcset'), './assets/img/fixture-card-2x.png 2x');
    view.id('fixture').click();
    await view.clock.advance(0);
    assert.equal(view.id('hero-card').getAttribute('src'), './assets/img/fixture-card.png');
    assert.equal(view.id('home-hero').classList.contains('no-banner'), true);
});

test('games: the generic page shows a game without art or Show 23 features', async () => {
    const view = open();
    await view.clock.advance(0);
    view.id('fixture').click();
    await view.clock.advance(0);
    assert.equal(view.id('fixture').classList.contains('active'), true);
    assert.equal(view.id('show23').classList.contains('active'), false);
    assert.equal(view.id('hero-title').textContent, 'Fixture');
    assert.equal(view.id('hero-card').hidden, true);
    assert.equal(view.id('hero-card-blank').hidden, false);
    assert.equal(view.id('hero-card-blank').textContent, 'F');
    assert.equal(view.id('home-hero').classList.contains('no-banner'), true);
    assert.equal(view.id('home-hero').style.backgroundImage, '');
    assert.equal(view.id('cards-panel').hidden, true);
    assert.equal(view.id('mods').hidden, true);
    assert.equal(view.id('scorebug').hidden, false);
    assert.equal(view.id('game-state').textContent, 'Ready');
    assert.match(view.id('game-meta').textContent, /fixture-install/);
    view.id('show23').click();
    await view.clock.advance(0);
    assert.equal(view.id('cards-panel').hidden, false);
    assert.equal(view.id('mods').hidden, false);
    assert.equal(view.id('scorebug').hidden, false);
    assert.equal(view.id('home-hero').classList.contains('no-banner'), false);
});

test('games: the developer setting gates Match data on supporting tiles', async () => {
    const defaultView = open();
    await defaultView.clock.advance(0);
    assert.equal(defaultView.id('match-data-open').hidden, true);
    const view = open({ 'get-settings': { language: 'en', developerVersus: true }, 'get-match-data': { supported: true, busy: false, ready: false, problem: 'setup' } },
        ['app/match-data-view.js']);
    await view.clock.advance(0);
    const button = view.id('match-data-open');
    assert.equal(button.hidden, false, 'Show 23 offers Match data');
    button.click();
    await view.clock.advance(0);
    assert.equal(view.sent('get-match-data').at(-1).payload.game, 'show23');
    view.id('match-data-close').click();
    view.id('fixture').click();
    await view.clock.advance(0);
    assert.equal(button.hidden, true, 'the fixture tile has no match data');
    view.id('show23').click();
    await view.clock.advance(0);
    assert.equal(button.hidden, false);
});

test('games: Play on the fixture tile leaves the Show 23 tile Ready', async () => {
    const play = session();
    const view = open({ 'play-fixture': play.start, 'stop-fixture-play': play.stop, 'get-fixture-play': play.status });
    await view.clock.advance(0);
    view.id('fixture').click();
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(0);
    assert.equal(view.sent('play-fixture').length, 1);
    assert.equal(view.sent('play-fixture')[0].payload.playerName, 'Player');
    assert.match(view.id('game-state').textContent, /^Playing/);
    assert.equal(view.id('stop-play').hidden, false);

    view.id('show23').click();
    await view.clock.advance(0);
    assert.equal(view.id('hero-title').textContent, 'MLB The Show 23');
    assert.equal(view.id('game-state').textContent, 'Ready');
    assert.equal(view.id('play').hidden, false);
    assert.equal(view.id('play').disabled, false);
    assert.equal(view.id('stop-play').hidden, true);
    assert.equal(view.id('fixture').querySelector('.nav-state').classList.contains('accent'), true, 'the list shows the fixture playing');
    assert.equal(view.id('show23').querySelector('.nav-state').classList.contains('ok'), true);
    await view.clock.advance(1000);
    assert.equal(view.id('game-state').textContent, 'Ready', 'the fixture session keeps polling without repainting Show 23');

    view.id('fixture').click();
    await view.clock.advance(0);
    assert.match(view.id('game-state').textContent, /^Playing/);
    view.id('stop-play').click();
    await view.clock.advance(300);
    assert.equal(play.stopped, true);
    assert.equal(view.id('stop-play').hidden, true);
    assert.match(view.id('play-result-text').textContent, /stopped/i);
    assert.equal(view.sent('play-show23').length, 0);
    assert.equal(view.sent('stop-play').length, 0);
});

test('games: Show 23 Play leaves the fixture tile alone', async () => {
    const play = session();
    const view = open({ 'play-show23': play.start, 'stop-play': play.stop, 'get-play': play.status });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(0);
    assert.match(view.id('game-state').textContent, /^Playing/);
    view.id('fixture').click();
    await view.clock.advance(0);
    assert.equal(view.id('game-state').textContent, 'Ready');
    assert.equal(view.id('play').disabled, false);
    assert.equal(view.id('play-result').hidden, true);
    assert.equal(view.sent('play-fixture').length, 0);
    assert.equal(view.sent('get-fixture-play').length, 0, 'the fixture tile never polled a session it did not start');
});

test('games: showing the saving game on close preserves the player’s last selection', async () => {
    const view = open({
        'play-show23': true, 'get-play': { phase: 'saving' },
        'get-close-work': { play: true }, 'close': { pending: true }
    });
    view.window.showMessageBox = async () => 1;
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(0);
    view.id('fixture').click();
    await view.clock.advance(0);
    await view.window.requestLauncherClose();
    await view.clock.advance(0);
    assert.equal(view.id('home-hero').dataset.game, 'show23');
    assert.equal(view.sent('save-setting').filter(row => row.payload.key === 'lastGame').at(-1).payload.value, 'fixture');
});

test('games: setup runs per tile and each tile keeps its Set up view', async () => {
    let fixtureDone = false;
    const view = open({
        'get-fixture': { ready: false, setUp: false, folder: 'Q:\\Fixture\\fixture-install' },
        'setup-fixture': { busy: true },
        'get-fixture-setup': () => fixtureDone
            ? { busy: false, stages: { check: { state: 'done', findings: [] }, finish: { state: 'done', findings: [] } } }
            : { busy: true, stages: { check: { state: 'done', findings: [] }, verify: { state: 'running', findings: [] } } },
        'get-show23': { ready: false, setUp: false, folder: '' }
    });
    await view.clock.advance(0);
    view.id('fixture').click();
    await view.clock.advance(0);
    view.id('setup-open').click();
    assert.equal(view.id('setup-title').textContent, 'Set up Fixture');
    assert.equal(view.id('setup-back').textContent, 'Fixture');
    assert.equal(view.id('install-path').value, 'Q:\\Fixture\\fixture-install', 'the install folder is prefilled');
    view.id('base-choose').click();
    await view.clock.advance(0);
    view.id('setup-continue').click();
    await view.clock.advance(0);
    assert.equal(view.sent('setup-fixture').length, 1);
    assert.equal(view.sent('setup-fixture')[0].payload.install, 'Q:\\Fixture\\fixture-install');
    assert.equal(view.id('setup-progress').hidden, false);
    assert.equal(view.id('setup-title').textContent, 'Setting up Fixture');

    view.id('show23').click();
    await view.clock.advance(0);
    assert.equal(view.id('setup').hidden, true, 'Show 23 opens on its own Home');
    assert.equal(view.id('game-state').textContent, 'Not set up');
    view.id('setup-open').click();
    assert.equal(view.id('setup-picker').hidden, false, 'Show 23 has no setup running');
    assert.equal(view.id('setup-title').textContent, 'Set up MLB The Show 23');
    assert.equal(view.id('base-path').value, '');
    assert.equal(view.id('install-path').value, '');
    assert.equal(view.id('setup-continue').disabled, true);
    await view.clock.advance(480);
    assert.equal(view.id('setup-picker').hidden, false, 'the fixture polls do not repaint Show 23 setup');

    view.id('fixture').click();
    await view.clock.advance(0);
    assert.equal(view.id('setup').hidden, false, 'the fixture returns to its Set up view');
    assert.equal(view.id('setup-progress').hidden, false);
    assert.equal(view.id('setup-title').textContent, 'Setting up Fixture');
    fixtureDone = true;
    await view.clock.advance(200);
    assert.equal(view.id('setup-done').hidden, false, 'the fixture setup finished');
    assert.equal(view.id('setup-pending').hidden, true);
    assert.equal(view.sent('setup-show23').length, 0);

    view.id('show23').click();
    await view.clock.advance(0);
    assert.equal(view.id('setup').hidden, false, 'Show 23 also returns to the view it was left on');
    assert.equal(view.id('setup-picker').hidden, false);
    view.id('show23').click();
    await view.clock.advance(0);
    assert.equal(view.id('setup').hidden, true, 'the shown tile goes back to its Home');
    assert.equal(view.id('home-hero').hidden, false);
});

test('games: Verify Files results stay with their tile', async () => {
    const view = open({
        'verify-show23': true,
        'get-verify': { busy: false, message: 'Verified 3 files.', findings: [
            { id: 'verify.executable', state: 'passed', values: { part: 'base' } }] }
    });
    await view.clock.advance(0);
    view.id('verify').click();
    await view.clock.advance(0);
    assert.equal(view.id('game-verification').hidden, false);
    assert.match(view.id('game-status').textContent, /Verified 3 files/);
    view.id('fixture').click();
    await view.clock.advance(0);
    assert.equal(view.id('game-verification').hidden, true);
    assert.equal(view.id('game-status').hidden, true);
    view.id('show23').click();
    await view.clock.advance(0);
    assert.equal(view.id('game-verification').hidden, false);
    assert.match(view.id('game-status').textContent, /Verified 3 files/);
    assert.equal(view.sent('verify-fixture').length, 0);
});

test('games: closing asks first when any tile is playing', async () => {
    const view = open({ 'get-close-work': { play: true } });
    await view.clock.advance(0);
    view.window.requestLauncherClose();
    await view.clock.advance(0);
    assert.equal(view.messages.length, 1, 'a confirmation');
    assert.equal(view.sent('close').length, 0);
});

test('games: a minimized launcher comes back before it asks about closing, and only then', async () => {
    let work = { play: true };
    const order = [];
    const view = open({
        'get-close-work': () => work,
        'restore-minimized': () => { order.push('back on the screen'); return null; },
        'close': (_requests, payload) => {
            order.push(payload?.force ? 'close now' : 'close');
            return payload?.confirmed && !payload.force ? { pending: true } : null;
        }
    });
    view.window.showMessageBox = async () => { order.push('question'); return 1; };
    await view.clock.advance(0);
    await view.window.requestLauncherClose();
    assert.deepEqual(order, ['back on the screen', 'question', 'close']);
    // The game's server is still saving, and the launcher asks a second time.
    order.length = 0;
    await view.window.requestLauncherClose();
    assert.deepEqual(order, ['back on the screen', 'question', 'close now']);

    work = {};
    order.length = 0;
    const idle = open({
        'get-close-work': work,
        'restore-minimized': () => { order.push('back on the screen'); return null; },
        'close': () => { order.push('close'); return null; }
    });
    await idle.clock.advance(0);
    await idle.window.requestLauncherClose();
    assert.deepEqual(order, ['close'], 'without a question the window stays where it is');
});

test('games: closing lists the work it will stop', async () => {
    const work = { cards: true, setup: true, verify: true };
    const view = open({ 'get-close-work': work });
    await view.clock.advance(0);
    view.window.requestLauncherClose();
    await view.clock.advance(0);
    assert.equal(view.messages.length, 1);
    const message = JSON.stringify(view.messages[0]);
    assert.match(message, /continue.*next time/i);
    assert.match(message, /set up.*again/i);
    assert.match(message, /verify.*again/i);
    assert.equal(view.sent('close').length, 0);
});

test('games: confirming a close sends the confirmed command', async () => {
    const view = open({ 'get-close-work': { cards: true } });
    view.window.showMessageBox = async () => 1;
    await view.clock.advance(0);
    await view.window.requestLauncherClose();
    assert.equal(view.sent('close').length, 1);
    assert.equal(view.sent('close')[0].payload.confirmed, true);
});

test('games: Show 26 explains how to restart its card download after closing', async () => {
    const view = open({ 'get-close-work': { previewCards: true } });
    await view.clock.advance(0);
    await view.window.requestLauncherClose();
    assert.match(JSON.stringify(view.messages[0]), /MLB The Show 26.*Start it again from Cards/i);
    assert.equal(view.sent('close').length, 0);
});

test('games: the card download tile shows progress and Play remains available', async () => {
    let card = { supported: true, busy: true, page: 7, total: 20 };
    const play = session();
    const view = open({
        'get-settings': { playerName: 'Player', offline: false },
        'get-show23': { ...ready('Q:\\Fixture\\Show23'), runtimeInUse: true, cardImporting: true },
        'get-card-import': () => card,
        'get-play': play.status,
        'play-show23': () => {
            card = { supported: true, paused: true };
            return play.start();
        }
    });
    await view.clock.advance(0);
    assert.equal(view.id('show23').querySelector('.nav-card-status').textContent, 'Cards: 7/20');
    assert.equal(view.id('play').disabled, false);
    view.id('play').click();
    await view.clock.advance(250);
    assert.equal(play.started, 1);
    assert.equal(view.id('show23').querySelector('.nav-card-status').textContent, 'Cards paused');
});

test('games: without a games list the launcher shows the Show 23 tile alone', async () => {
    const view = open({ 'get-games': null });
    await view.clock.advance(0);
    const buttons = view.id('game-list').querySelectorAll('[data-game]');
    assert.deepEqual(buttons.map(button => button.dataset.game), ['show23']);
    assert.equal(view.id('games-caption').textContent, 'Game');
    assert.equal(buttons[0].querySelector('.nav-state'), null, 'one tile needs no state dot');
    assert.equal(view.id('hero-title').textContent, 'MLB The Show 23');
    assert.equal(view.sent('get-fixture').length, 0);
});

test('games: the new list strings exist in every language', async () => {
    const view = open();
    await view.clock.advance(0);
    const i18n = view.window.LauncherI18n;
    for (const language of ['en', 'fr', 'es', 'ru']) {
        i18n.setLanguage(language);
        assert.notEqual(i18n.t('nav.games'), 'nav.games', language);
        assert.notEqual(i18n.t('nav.games'), i18n.t('nav.caption'), language);
        assert.match(i18n.t('setup.title', { game: 'Fixture' }), /Fixture/, language);
        assert.match(i18n.t('setup.title', { game: 'MLB The Show 23' }), /MLB The Show 23$/, language);
    }
});
