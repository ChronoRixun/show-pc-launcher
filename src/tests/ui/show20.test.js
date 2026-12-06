const assert = require('node:assert/strict');
const { page, test } = require('./harness');

function open(cardStatus) {
    const calls = [];
    let cards = cardStatus;
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/launcher-update.js', 'ui/message-box.js', 'app/main.js'],
        backend: { handle(command, payload) {
            calls.push({ command, payload });
            return {
                'get-settings': { language: 'en' },
                'get-games': [{ key: 'show20', displayName: 'MLB The Show 20',
                    features: { cardImport: true }, commands: { status: 'get-show20' } }],
                'get-show20': { ready: true, setUp: true },
                'get-card-import': cards,
                'start-card-import': 'started',
                'cancel-card-import': true
            }[command];
        } }
    });
    return { ...view, id: id => view.document.getElementById(id),
        send: command => calls.filter(call => call.command === command),
        setCards: status => { cards = status; } };
}

test('Show 20 Cards explains the update requirement when the server has no importer', async () => {
    const view = open({ supported: false, blocked: 'unsupported' });
    await view.clock.advance(0);
    assert.equal(view.id('cards-panel').hidden, false);
    assert.equal(view.id('cards-unavailable').hidden, false);
    assert.match(view.id('cards-unavailable').textContent, /next MLB The Show 20 engine and server update/i);
    assert.equal(view.id('cards-download').hidden, true);
    assert.equal(view.id('unlock-all-cards-row').hidden, true);
    assert.equal(view.id('mods').hidden, true);
    assert.equal(view.id('versus-open').hidden, true);
});

test('Show 20 confirms the first download, estimates from slow pages and never waits for pictures', async () => {
    const view = open({ supported: true });
    await view.clock.advance(0);
    assert.equal(view.id('cards-download').hidden, false);
    assert.equal(view.id('cards-unavailable').hidden, true);
    assert.equal(view.id('unlock-all-cards-row').hidden, true);
    view.id('import-cards').click();
    await view.clock.advance(0);
    const box = view.id('message-box');
    assert.match(box.querySelector('.mb-content').textContent, /about 30 minutes.*keep using.*cancel.*continues/i);
    assert.equal(view.send('start-card-import').length, 0);
    const [later, download] = box.querySelectorAll('button');
    assert.equal(later.textContent, 'Not now');
    assert.equal(download.textContent, 'Download');
    const progress = (page) => ({ supported: true, busy: true, page, total: 380 });
    view.setCards(progress(1));
    download.click();
    await view.clock.advance(0);
    assert.equal(view.send('start-card-import')[0].payload.game, 'show20');
    view.setCards(progress(100));
    await view.clock.advance(250);
    assert.doesNotMatch(view.id('cards-progress-text').textContent, /less than a minute/);
    await view.clock.advance(3750);
    view.setCards(progress(101));
    await view.clock.advance(250);
    assert.match(view.id('cards-progress-text').textContent, /Page 101 of 380 · about 19 min left/);
    assert.equal(view.id('cards-progress').getAttribute('value'), '101');
    view.setCards(progress(380));
    await view.clock.advance(250);
    assert.equal(view.id('cards-pictures-row').hidden, true);
    assert.equal(view.id('cards-ratings-row').hidden, true);
    view.id('cancel-card-import').click();
    await view.clock.advance(0);
    assert.equal(view.send('cancel-card-import')[0].payload.game, 'show20');
    view.setCards({ supported: true, result: 'canceled' });
    await view.clock.advance(250);
    assert.match(view.id('cards-result').textContent, /finished pages are kept/i);
    assert.doesNotMatch(view.id('cards-result').textContent, /pictures/i);
});

test('Show 20 with ratings capability confirms both steps and uses the supplied ETA', async () => {
    const view = open({ supported: true, ratings: true, ratingsReady: false });
    await view.clock.advance(0);
    view.id('import-cards').click();
    await view.clock.advance(0);
    const box = view.id('message-box');
    assert.match(box.querySelector('.mb-content').textContent, /about 20 minutes for the cards.*about 25 to 30 minutes for the Live ratings/i);
    view.setCards({ supported: true, ratings: true, busy: true, step: 'cards', page: 8, total: 360, etaSeconds: 91 });
    box.querySelectorAll('button')[1].click();
    await view.clock.advance(0);
    assert.equal(view.id('cards-ratings-row').hidden, false);
    assert.match(view.id('cards-ratings-text').textContent, /after the cards/i);
    assert.match(view.id('cards-progress-text').textContent, /Page 8 of 360 · about 2 min left/);
    view.setCards({ supported: true, ratings: true, busy: true, step: 'ratings', page: 360, total: 360,
        ratingsPage: 27, ratingsTotal: 464, ratingsEtaSeconds: 931 });
    await view.clock.advance(250);
    assert.equal(view.id('cards-ratings').getAttribute('value'), '27');
    assert.equal(view.id('cards-ratings').getAttribute('max'), '464');
    assert.match(view.id('cards-ratings-text').textContent, /Live ratings: page 27 of 464 · about 16 min left/);
    assert.match(view.id('show20').querySelector('.nav-card-status').textContent, /Live ratings: page 27 of 464/);
    view.setCards({ supported: true, ratings: true, step: 'ratings', result: 'network' });
    await view.clock.advance(250);
    assert.match(view.id('cards-result').textContent, /Live ratings.*connection failed/i);
    assert.match(view.id('cards-result').textContent, /next download continues where it left off/i);
});

test('Show 20 estimates from network pages with null ETA after cached replay', async () => {
    const progress = page => ({ supported: true, ratings: true, busy: true, step: 'ratings',
        ratingsPage: page, ratingsTotal: 464, ratingsEtaSeconds: null, ratingsReusedPages: 27 });
    const view = open(progress(25));
    await view.clock.advance(0);
    await view.clock.advance(1000);
    view.setCards(progress(26));
    await view.clock.advance(250);
    assert.match(view.id('cards-ratings-text').textContent, /Estimating time left/);
    view.setCards(progress(27));
    await view.clock.advance(250);
    view.setCards(progress(28));
    await view.clock.advance(250);
    assert.match(view.id('cards-ratings-text').textContent, /Estimating time left/);
    await view.clock.advance(2000);
    view.setCards(progress(29));
    await view.clock.advance(250);
    assert.match(view.id('cards-ratings-text').textContent, /about 17 min left/);
});

test('Show 20 displays the installed runtime immediately after Set up', async () => {
    let installed = '';
    const selectedFolders = ['Q:/Fixture/Show20 base', 'Q:/Fixture/Show20 install'];
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/launcher-update.js', 'app/game-channel-view.js', 'app/main.js'],
        backend: { handle(command) {
            switch (command) {
                case 'get-settings': return { language: 'en', channel: 'stable' };
                case 'get-games': return [{ key: 'show20', displayName: 'MLB The Show 20',
                    features: { runtimeChannel: true, setupPackages: false },
                    commands: { status: 'get-show20', setup: 'setup-show20', setupStatus: 'get-show20-setup' } }];
                case 'get-show20': return { ready: !!installed, setUp: !!installed, version: '1.00' };
                case 'get-game-channel': return { game: 'show20', installed, latest: '0.1.1',
                    cached: installed ? '' : '0.1.1', phase: 'up-to-date' };
                case 'browse-folder': return selectedFolders.shift();
                case 'setup-show20': return { busy: true };
                case 'get-show20-setup':
                    installed = '0.1.1';
                    return { busy: false, stages: { finish: { state: 'done', findings: [] } } };
            }
            return null;
        } }
    });
    const id = name => view.document.getElementById(name);
    await view.clock.advance(0);
    assert.equal(id('scorebug-runtime').textContent, '—');
    id('setup-open').click();
    id('base-choose').click();
    await view.clock.advance(0);
    id('install-folder').click();
    await view.clock.advance(0);
    id('setup-continue').click();
    await view.clock.advance(0);
    assert.equal(id('setup-done').hidden, false);
    id('setup-done').click();
    await view.clock.advance(0);
    assert.equal(id('scorebug-runtime').textContent, '0.1.1', 'Home reflects the version activated by Set up');
    assert.equal(id('game-channel-version-show20').textContent, 'Engine and server · 0.1.1');
});
