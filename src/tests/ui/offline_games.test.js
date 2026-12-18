const assert = require('node:assert/strict');
const { page, test } = require('./harness');

function open(hidden = [], setUp = [], settings = {}) {
    const games = [20, 21, 22, 23, 24, 26].filter(year => !hidden.includes(year)).map(year => ({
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
        ['show20', 'show21', 'show22', 'show23', 'show24', 'show26']);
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
