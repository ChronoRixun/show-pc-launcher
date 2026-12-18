const assert = require('node:assert/strict');
const { page, test } = require('./harness');

function open(hidden = []) {
    // get-games puts Show 23 first, followed by the other titles in key order.
    const games = [23, 20, 21, 22, 24, 26].filter(year => !hidden.includes(year)).map(year => ({
        key: 'show' + year, displayName: 'MLB The Show ' + year,
        commands: { status: 'get-show' + year },
        ...([21, 22].includes(year) ? { updateVersion: '', features: { setupPackages: false } } : {})
    }));
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/launcher-update.js', 'ui/message-box.js', 'app/main.js'],
        backend: { handle(command) {
            if (command === 'get-games') return games;
            if (command === 'get-settings') return { language: 'en' };
            if (command.startsWith('get-show')) return { ready: false, setUp: false };
        } }
    });
    return { ...view, id: id => view.document.getElementById(id) };
}

test('Home opens on Show 23 and lists both demos after it in the sidebar', async () => {
    const view = open();
    await view.clock.advance(0);
    assert.equal(view.id('home-hero').dataset.game, 'show23');
    assert.deepEqual(Array.from(view.id('game-list').children, tile => tile.dataset.game),
        ['show20', 'show23', 'show21', 'show22', 'show24', 'show26']);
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
