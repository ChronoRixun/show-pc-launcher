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
        assert.match(note, /0\.1\.0 tech demo: offline Exhibition\. Diamond Dynasty is next\./);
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
        features: { setupPackages: false },
        commands: { status: 'get-show' + year, play: 'play-show' + year, playStatus: 'get-show' + year + '-play' }
    });
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/launcher-update.js', 'ui/message-box.js', 'app/main.js'],
        backend: { handle(command) {
            if (Object.hasOwn(replies, command)) return replies[command];
            if (command === 'get-games') return games;
            if (command === 'get-settings') return { language: 'en' };
            if (command.startsWith('get-show')) return { ready: false, setUp: false };
        } }
    });
    return { ...view, id: id => view.document.getElementById(id) };
}

test('International Classic explains the pilot on Home and Setup and offers no Mods page', async () => {
    const view = openWith('24intl');
    await view.clock.advance(0);
    view.id('show24intl').click();
    await view.clock.advance(0);
    const note = 'International Classic pilot: offline Exhibition with 16 national teams. Other modes are not available yet.';
    assert.equal(view.id('offline-demo').textContent, note);
    assert.equal(view.id('mods').hidden, true);
    view.id('setup-open').click();
    await view.clock.advance(0);
    assert.ok(view.id('setup-lede').textContent.includes(note));
    assert.equal(view.id('setup-update').hidden, true);
});

const editionRefusal = 'ERROR: International Classic needs MLB The Show 24 version 1.00: unexpected executable';
const editionMessage = 'This edition needs MLB The Show 24 version 1.00. Set up again with your unpacked 1.00 game folder.';
const longRefusal = editionRefusal.padEnd(300, 'x');

for (const { name, year, code, log, message, detail } of [
    { name: 'shows the matching refusal line with a 300-character limit', year: '24intl', code: 1,
        log: 'Starting engine\r\n' + longRefusal + ' (truncated)\r\nExiting', message: editionMessage, detail: longRefusal },
    { name: 'keeps the generic message when the prefix is mid-line', year: '24intl', code: 1,
        log: 'Log entry: ' + editionRefusal },
    { name: 'keeps the generic message for another exit code', year: '24intl', code: 2, log: editionRefusal },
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
