const assert = require('node:assert/strict');
const { page, test } = require('./harness');

function open(hidden = [], setUp = [], settings = {}) {
    const games = [20, 21, 22, 23, 24, '24intl', 26].filter(year => !hidden.includes(year)).map(year => ({
        key: 'show' + year, displayName: 'MLB The Show ' + year,
        state: setUp.includes(year) ? 'setUp' : 'notSetUp',
        commands: { status: 'get-show' + year },
        ...([21, 22].includes(year) ? { updateVersion: '', features: { setupPackages: false } } : {})
    }));
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/launcher-update.js', 'ui/message-box.js', 'app/main.js'],
        backend: { handle(command, payload) {
            if (command === 'get-games') return games;
            if (command === 'get-settings') return { language: 'en', ...settings };
            if (command === 'save-setting') { settings[payload.key] = payload.value; return true; }
            const game = games.find(game => game.commands.status === command);
            if (game) return { ready: false, setUp: game.state === 'setUp' };
        } }
    });
    return { ...view, id: id => view.document.getElementById(id) };
}

test('Fresh Home opens on Show 23 with the sidebar in year order', async () => {
    const view = open();
    await view.clock.advance(0);
    assert.equal(view.id('home-hero').dataset.game, 'show23');
    assert.deepEqual(Array.from(view.id('game-list').children, tile => tile.dataset.game),
        ['show20', 'show21', 'show22', 'show23', 'show24', 'show24intl', 'show26']);
    assert.equal(view.id('show23').getAttribute('aria-current'), 'page');
});

test('Sidebar navigation moves from Show 23 to 22 and saves only on activation', async () => {
    const settings = {};
    const view = open([], [], settings);
    await view.clock.advance(0);
    const nav = view.window.FocusNav;
    const buttons = [...view.id('game-list').children];
    nav.setRectSource(element => {
        const index = buttons.indexOf(element);
        const top = index < 0 ? 400 : index * 52;
        return { left: 0, top, width: 150, height: 52, right: 150, bottom: top + 52 };
    });
    view.id('show23').focus();
    nav.press('ArrowUp', 'key');
    assert.equal(view.document.activeElement.id, 'show22');
    await view.clock.advance(0);
    assert.equal(settings.lastGame, undefined);
    nav.press('Enter', 'pad');
    await view.clock.advance(0);
    assert.equal(view.id('home-hero').dataset.game, 'show22');
    assert.equal(settings.lastGame, 'show22');
});

test('Home picks the earliest set-up game, even without a runtime, and remembers explicit selections', async () => {
    const settings = {};
    const view = open([], [24, 21, 23], settings);
    await view.clock.advance(0);
    assert.equal(view.id('home-hero').dataset.game, 'show21');
    assert.equal(settings.lastGame, undefined);
    view.id('show24').click();
    view.id('show26').click();
    await view.clock.advance(0);
    assert.equal(settings.lastGame, 'show26');
    const reopened = open([], [20, 21], settings);
    await reopened.clock.advance(0);
    assert.equal(reopened.id('home-hero').dataset.game, 'show26');
    assert.equal(reopened.id('show26').getAttribute('aria-current'), 'page');
});

test('Home ignores a hidden or unknown last game and uses the usual fallbacks', async () => {
    const hidden = open([21], [21, 24, 26], { lastGame: 'show21' });
    await hidden.clock.advance(0);
    assert.equal(hidden.id('home-hero').dataset.game, 'show24');
    const unknown = open([], [], { lastGame: 'constructor' });
    await unknown.clock.advance(0);
    assert.equal(unknown.id('home-hero').dataset.game, 'show23');
});

for (const hidden of [[21], [22], [21, 22]]) {
    test('Home respects the build hiding Show ' + hidden.join(' and '), async () => {
        const view = open(hidden);
        await view.clock.advance(0);
        for (const year of [21, 22]) assert.equal(!!view.id('show' + year), !hidden.includes(year));
    });
}

for (const year of [21, 22]) {
    test('Show ' + year + ' explains offline Exhibition and only takes a base folder', async () => {
        const view = open();
        await view.clock.advance(0);
        view.id('show' + year).click();
        await view.clock.advance(0);
        assert.equal(view.id('home-hero').dataset.game, 'show' + year);
        assert.equal(view.id('offline-demo').hidden, false);
        assert.equal(view.id('home-update').hidden, true);
        const note = view.id('offline-demo').textContent;
        assert.match(note, /^Early version: plays offline\. We’ve tested Exhibition the most\. The main menu/);
        assert.match(note, /network error.*OK/);
        view.id('setup-open').click();
        await view.clock.advance(0);
        assert.equal(view.id('setup-picker').hidden, false);
        assert.equal(view.id('base-kind').hidden, true);
        assert.equal(view.id('setup-update').hidden, true);
        assert.equal(view.id('setup-update-label').textContent, '');
        assert.ok(view.id('setup-lede').textContent.includes(note));
        assert.match(view.id('setup-lede').textContent, /1\.00/);
        view.id('setup-cancel').click();
        view.id('show23').click();
        await view.clock.advance(0);
        assert.equal(view.id('offline-demo').hidden, true);
        assert.equal(view.id('home-update').hidden, false);
        assert.match(view.id('home-update-label').textContent, /1\.21/);
    });
}

function openWith(year, replies = {}) {
    const games = [{ key: 'show23', displayName: 'MLB The Show 23' }];
    if (year) games.push({
        key: 'show' + year, displayName: 'MLB The Show ' + year, updateVersion: '',
        features: { setupPackages: false, ...(year === '24intl' ? { mods: true } : {}) },
        commands: { status: 'get-show' + year, setup: 'setup-show' + year,
            play: 'play-show' + year, playStatus: 'get-show' + year + '-play' }
    });
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/launcher-update.js', 'ui/message-box.js', 'app/mods-view.js', 'app/main.js'],
        backend: { handle(command, payload) {
            if (Object.hasOwn(replies, command)) {
                const reply = replies[command];
                return typeof reply === 'function' ? reply(payload) : reply;
            }
            if (command === 'get-games') return games;
            if (command === 'get-settings') return { language: 'en' };
            if (command.startsWith('get-show')) return { ready: false, setUp: false };
        } }
    });
    return { ...view, id: id => view.document.getElementById(id) };
}

test('International Classic explains the demo on Home and Setup and has its own Mods page', async () => {
    const view = openWith('24intl');
    await view.clock.advance(0);
    view.id('show24intl').click();
    await view.clock.advance(0);
    const note = 'International Classic plays offline with 16 national teams. It has Exhibition, and the Beta adds a tournament against the computer.';
    assert.equal(view.id('offline-demo').textContent, note);
    assert.equal(view.id('mods').hidden, false);
    assert.equal(view.id('originals-mods-note').textContent,
        "International Classic has its own mods. Show 24's mods stay in Show 24.");
    view.id('setup-open').click();
    await view.clock.advance(0);
    assert.ok(view.id('setup-lede').textContent.includes(note));
    assert.equal(view.id('setup-update').hidden, true);
});

test('International Classic Mods shows pack warnings and skipped menus with no faces or roster saves', async () => {
    const view = openWith('24intl', {
        'get-mods': ({ game }) => {
            assert.equal(game, 'show24intl');
            return { installed: true, supported: true, mods: [
                { name: 'Fixtures', enabled: true, files: 4, editionReplacements: 2, editionMenus: 2 },
                { name: 'Single', enabled: true, files: 2, editionReplacements: 1, editionMenus: 1 }
            ] };
        }
    });
    await view.clock.advance(0);
    view.id('show24intl').click();
    await view.clock.advance(0);
    view.id('mods').click();
    await view.clock.advance(0);
    const panel = view.id('show24intl-mods-panel');
    assert.match(panel.textContent, /Replaces 2 files that International Classic builds itself/);
    assert.match(panel.textContent, /Remove the pack to get them back\./);
    assert.match(panel.textContent, /2 menu files are skipped: International Classic always uses its own checked copies\./);
    // One file reads in the singular.
    assert.match(panel.textContent, /Replaces 1 file that International Classic builds itself/);
    assert.match(panel.textContent, /Remove the pack to get it back\./);
    assert.match(panel.textContent, /1 menu file is skipped: International Classic always uses its own checked copy\./);
    assert.doesNotMatch(panel.textContent, /\b1 files\b|\b1 menu files\b/);
    assert.equal(panel.querySelector('.faces-import'), null);
    assert.equal(panel.querySelector('.roster-area').textContent, '');
});

test('International Classic mod notices and Play limit are translated in all four languages', async () => {
    const view = openWith('24intl');
    await view.clock.advance(0);
    const i18n = view.window.LauncherI18n;
    const keys = ['originals.mods', 'mods.editionReplacements', 'mods.editionMenus', 'play.editionModLimit',
        'mods.editionReplacementsOne', 'mods.editionMenusOne'];
    const values = { count: 4, reserved: 154 };
    const english = keys.map(key => i18n.t(key, values));
    assert.equal(english[3],
        'Too many mod files for International Classic: it keeps 154 for its own files. Turn off a pack and try again.');
    for (const language of ['en', 'es', 'fr', 'ru']) {
        i18n.setLanguage(language);
        keys.forEach((key, index) => {
            const text = i18n.t(key, values);
            assert.notEqual(text, key);
            if (index > 0 && index < 4) assert.ok(text.includes(index === 3 ? '154' : '4'), language + ' ' + key);
            if (language !== 'en') assert.notEqual(text, english[index], language + ' ' + key);
        });
    }
});

test('International Classic lists all originals, scrolls with keyboard and controller, and checks only once per action', async () => {
    const groups = ['rosters', 'logos', 'uniforms', 'menus'];
    const files = Array.from({ length: 160 }, (_, i) => ({
        group: groups[i % groups.length], state: i === 0 ? 'changed' : i === 1 ? 'unreadable' : 'missing',
        where: 'Q:\\Base ü\\synthetic-' + i, ...(i === 0 ? { found: 'f'.repeat(64), sourceState: 'missing' } : {})
    }));
    const requests = [];
    let releasePicker, releaseCheck, clipboard;
    const view = openWith('24intl', {
        'get-show24intl': { ready: true, folder: 'Q:\\Install', baseFolder: 'Q:\\Base ü',
            originals: { state: 'missing', files } },
        'browse-folder': () => new Promise(resolve => { releasePicker = resolve; }),
        'check-show24intl-originals': payload => {
            requests.push(payload.source);
            return new Promise(resolve => { releaseCheck = resolve; });
        },
        'copy-to-clipboard': payload => { clipboard = payload; return { success: true }; }
    });
    await view.clock.advance(0);
    view.id('show24intl').click();
    await view.clock.advance(0);
    const list = view.id('originals-list');
    assert.equal(view.id('play').disabled, true);
    assert.match(view.id('originals-status').textContent, /160/);
    assert.match(view.id('game-meta').textContent, /Install.*Base ü/);
    assert.equal(list.querySelectorAll('li').length, 160);
    assert.deepEqual([...list.querySelectorAll('h3')].map(row => row.textContent),
        ['Rosters', 'Logos and scoreboards', 'Uniforms', 'Menu text']);
    assert.match(list.textContent, /ffff.*Other folder · missing/);
    assert.match(list.textContent, /can’t be read/);
    const deltas = [];
    list.scrollHeight = 1000;
    list.clientHeight = 200;
    list.scrollBy = ({ top }) => deltas.push(top);
    list.focus();
    view.window.FocusNav.press('ArrowDown', 'key');
    await view.clock.advance(500);
    view.window.FocusNav.press('ArrowDown', 'pad');
    assert.deepEqual(deltas, [80, 80]);
    assert.equal(view.document.activeElement.id, 'originals-list');

    view.id('originals-folder').click();
    view.id('originals-folder').click();
    await view.clock.advance(0);
    releasePicker('Q:\\Backup folder');
    await view.clock.advance(0);
    assert.deepEqual(requests, ['Q:\\Backup folder']);
    releaseCheck(true);
    await view.clock.advance(0);
    assert.equal(view.document.activeElement.id, 'originals-folder');
    view.id('originals-recheck').click();
    view.id('originals-recheck').click();
    await view.clock.advance(0);
    assert.deepEqual(requests, ['Q:\\Backup folder', '']);
    releaseCheck(true);
    await view.clock.advance(0);
    assert.equal(view.document.activeElement.id, 'originals-recheck');
    view.id('originals-copy').click();
    await view.clock.advance(0);
    assert.equal(clipboard.redact, true);
    assert.match(clipboard.text, /synthetic-159/);
});

test('International Classic status follows missing originals and recovers after rechecking', async () => {
    let originals = { state: 'missing' };
    const view = openWith('24intl', {
        'get-show24intl': () => ({ ready: true, setUp: true, originals }),
        'check-show24intl-originals': () => { originals = { state: 'complete' }; return true; }
    });
    await view.clock.advance(0);
    const tile = view.id('show24intl');
    tile.click();
    await view.clock.advance(0);
    const dot = tile.querySelector('.nav-state');
    assert.match(view.id('game-state').textContent, /files/i);
    assert.equal(view.id('play').disabled, true);
    assert.equal(tile.getAttribute('title'), view.id('game-state').textContent);
    assert.equal(view.id('game-state').textContent, 'Original files needed');
    assert.equal(dot.className, 'dot nav-state warn');
    assert.equal(view.id('game-pill').className, 'pill warn');
    assert.equal(view.id('game-state-dot').className, 'dot warn');

    view.id('originals-recheck').click();
    await view.clock.advance(0);
    assert.equal(view.id('game-state').textContent, 'Ready');
    assert.equal(view.id('play').disabled, false);
    assert.equal(tile.getAttribute('title'), 'Ready');
    assert.equal(dot.className, 'dot nav-state ok');
    assert.equal(view.id('game-pill').className, 'pill ok');
    assert.equal(view.id('game-state-dot').className, 'dot ok');
});

for (const [language, choose, again] of [
    ['en', 'Choose a folder with the originals', 'Check again'],
    ['fr', 'Choisir un dossier avec les fichiers d’origine', 'Vérifier à nouveau'],
    ['es', 'Elegir una carpeta con los originales', 'Comprobar de nuevo'],
    ['ru', 'Выбрать папку с исходными файлами', 'Проверить снова']
]) {
    test('International Classic originals instructions are shown in ' + language, async () => {
        const view = openWith('24intl', {
            'get-settings': { language },
            'get-show24intl': { ready: true, originals: { state: 'notChecked' } }
        });
        await view.clock.advance(0);
        view.id('show24intl').click();
        await view.clock.advance(0);
        assert.equal(view.id('originals-panel').hidden, false);
        assert.equal(view.id('originals-folder').textContent, choose);
        assert.equal(view.id('originals-recheck').textContent, again);
    });
}

async function classicPicker(source, language = 'en') {
    const submitted = [];
    const view = openWith('24intl', {
        'get-settings': { language },
        'get-show24intl': { folder: 'Q:\\Classic install' },
        'get-show24intl-base': source,
        'browse-folder': 'Q:\\Manual',
        'setup-show24intl': payload => { submitted.push(payload); return { canceled: true }; }
    });
    await view.clock.advance(0);
    view.id('show24intl').click();
    await view.clock.advance(0);
    view.id('setup-open').click();
    await view.clock.advance(0);
    return { ...view, submitted };
}

test('International Classic reuses only the base after an explicit choice and separate Continue', async () => {
    const path = 'Q:\\Base ü';
    const view = await classicPicker({ path });
    assert.equal(view.id('base-show24').hidden, false);
    assert.equal(view.id('base-path').value, '');
    assert.equal(view.id('setup-continue').disabled, true);
    view.id('base-show24').click();
    await view.clock.advance(0);
    assert.equal(view.id('base-path').value, path);
    assert.equal(view.id('install-path').value, 'Q:\\Classic install');
    assert.equal(view.id('setup-update').hidden, true);
    assert.equal(view.submitted.length, 0);
    assert.equal(view.id('setup-continue').disabled, false);
    view.id('setup-continue').click();
    await view.clock.advance(0);
    assert.equal(view.submitted.length, 1);
    const request = view.submitted[0];
    assert.equal(request.kind, 'folder');
    assert.equal(request.base, path);
    assert.equal(request.install, 'Q:\\Classic install');
    assert.equal(Object.hasOwn(request, 'update'), false);
    assert.equal(Object.hasOwn(request, 'show24Source'), false);
    assert.equal(view.id('base-show24').hidden, false);
});

test('International Classic keeps manual selection available for a missing or changed Show 24 base', async () => {
    const missing = await classicPicker({});
    assert.equal(missing.id('base-show24').hidden, true);
    missing.id('base-choose').click();
    await missing.clock.advance(0);
    assert.equal(missing.id('base-path').value, 'Q:\\Manual');

    let source = { path: 'Q:\\Stock' };
    const view = await classicPicker(() => source);
    view.id('base-choose').click();
    await view.clock.advance(0);
    source = {};
    view.id('base-show24').click();
    await view.clock.advance(0);
    assert.equal(view.id('base-path').value, 'Q:\\Manual');
    assert.equal(view.id('base-show24').hidden, true);
    assert.equal(view.submitted.length, 0);
});

test('International Classic drops a vanished shortcut selection and ignores a late reply after manual selection', async () => {
    let source = { path: 'Q:\\Stock' };
    const view = await classicPicker(() => source);
    view.id('base-show24').click();
    await view.clock.advance(0);
    source = {};
    view.id('base-show24').click();
    await view.clock.advance(0);
    assert.equal(view.id('base-path').value, '');
    assert.equal(view.id('setup-continue').disabled, true);
    assert.equal(view.submitted.length, 0);

    let finish;
    source = { path: 'Q:\\Stock' };
    const delayed = await classicPicker(() => source);
    source = new Promise(resolve => { finish = resolve; });
    delayed.id('base-show24').click();
    await delayed.clock.advance(0);
    delayed.id('base-choose').click();
    await delayed.clock.advance(0);
    finish({ path: 'Q:\\Stock' });
    await delayed.clock.advance(0);
    assert.equal(delayed.id('base-path').value, 'Q:\\Manual');
    assert.equal(delayed.submitted.length, 0);
});

test('International Classic describes a shared installed copy in all languages and clears the hint on manual selection', async () => {
    for (const language of ['en', 'es', 'fr', 'ru']) {
        const view = await classicPicker({ path: 'Q:\\Stock\\base', installedCopy: true }, language);
        assert.match(view.id('base-show24').textContent, /Show 24/);
        view.id('base-show24').click();
        await view.clock.advance(0);
        assert.match(view.id('base-hint').textContent, /Show 24/);
        view.id('base-choose').click();
        await view.clock.advance(0);
        assert.equal(view.id('base-path').value, 'Q:\\Manual');
        assert.doesNotMatch(view.id('base-hint').textContent, /Show 24/);
        view.id('show23').click();
        await view.clock.advance(0);
        view.id('setup-open').click();
        await view.clock.advance(0);
        assert.equal(view.id('base-show24').hidden, true);
    }
});

const editionRefusal = 'ERROR: International Classic needs MLB The Show 24 version 1.00: unexpected executable';
const editionMessage = 'This edition needs MLB The Show 24 version 1.00. Set up again with your unpacked 1.00 game folder.';
const longRefusal = editionRefusal.padEnd(300, 'x');

for (const { name, year, code, log, message, detail } of [
    { name: 'shows the matching refusal line with a 300-character limit', year: '24intl', code: 1,
        log: 'Starting engine\r\n' + longRefusal + ' (truncated)\r\nExiting', message: editionMessage, detail: longRefusal },
    { name: 'points to the originals panel when the engine names a menu file', year: '24intl', code: 1,
        log: 'ERROR: International Classic: frontend.lang_en changed',
        message: 'frontend.lang_en is not the original file. See Original files below.' },
    { name: 'keeps the generic message when the prefix is mid-line', year: '24intl', code: 1,
        log: 'Log entry: ' + editionRefusal },
    { name: 'shows the refusal when the engine crashed while closing', year: '24intl', code: 3,
        log: editionRefusal + '\ncrash dump line\nlast line', message: editionMessage, detail: editionRefusal },
    { name: 'names the menu file when the engine crashed while closing', year: '24intl', code: 3,
        log: 'ERROR: International Classic requires the original 01.00 PS4/UI/FRONTEND/FRONTEND.LANG_EN\ncrash dump line',
        message: 'FRONTEND.LANG_EN is not the original file. See Original files below.',
        detail: 'ERROR: International Classic requires the original 01.00 PS4/UI/FRONTEND/FRONTEND.LANG_EN' },
    { name: 'keeps the generic message for a crash without a refusal', year: '24intl', code: 3, log: 'crash dump line' },
    { name: 'keeps the generic message for another game', year: '24', code: 1, log: editionRefusal }
]) {
    test('Play ' + name, async () => {
        const game = 'show' + year;
        const view = openWith(year, {
            'get-settings': { language: 'en', playerName: 'Player' },
            ['get-' + game]: { ready: true },
            ['play-' + game]: true,
            ['get-' + game + '-play']: { phase: 'idle', result: 'engineExit', code, log }
        });
        await view.clock.advance(0);
        view.id(game).click();
        await view.clock.advance(0);
        view.id('play').click();
        await view.clock.advance(0);
        assert.equal(view.id('play-result').hidden, false);
        assert.equal(view.id('play-result-text').textContent, message ?? `The game engine exited with code ${code}.`);
        assert.equal(view.id('play-result-log').textContent, detail ?? log);
    });
}
