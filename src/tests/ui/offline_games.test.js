const assert = require('node:assert/strict');
const { page, test } = require('./harness');

function open(year) {
    const games = [{ key: 'show23', displayName: 'MLB The Show 23' }];
    if (year) games.push({
        key: 'show' + year, displayName: 'MLB The Show ' + year, updateVersion: '',
        features: { setupPackages: false }, commands: { status: 'get-show' + year }
    });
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

test('The normal game list does not add the hidden demos', async () => {
    const view = open();
    await view.clock.advance(0);
    assert.ok(view.id('show23'));
    assert.ok(!view.id('show21') && !view.id('show22') && !view.id('show24intl'));
});

test('International Classic explains the pilot on Home and Setup and offers no Mods page', async () => {
    const view = open('24intl');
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

for (const year of [21, 22]) {
    test('Show ' + year + ' explains offline Exhibition and only takes a base folder', async () => {
        const view = open(year);
        await view.clock.advance(0);
        view.id('show' + year).click();
        await view.clock.advance(0);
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
