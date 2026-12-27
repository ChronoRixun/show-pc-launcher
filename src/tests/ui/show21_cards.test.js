const assert = require('node:assert/strict');
const { page, test } = require('./harness');

const beta = { supported: true };
const offline = { supported: false, blocked: 'unsupported' };
const pictureWords = /picture|image|imagen|imágenes|изображени/i;

function open(cardStatus, language = 'en', play = null, waiting = null) {
    const calls = [];
    let cards = cardStatus;
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/launcher-update.js', 'ui/message-box.js', ...(waiting ? ['app/game-channel-view.js'] : []), 'app/main.js'],
        backend: { handle(command, payload) {
            calls.push({ command, payload });
            return {
                'get-settings': { language, playerName: 'Player' },
                'get-games': [{ key: 'show21', displayName: 'MLB The Show 21', updateVersion: '',
                    features: { cardImport: true, setupPackages: false, versions: !!waiting }, commands: { status: 'get-show21', ...(play ? { play: 'play-show21', playStatus: 'get-play', stopPlay: 'stop-play' } : {}) } }],
                'get-play': play && play(),
                'play-show21': true,
                // The page never offers Start over for Show 21, even if a reply said so.
                'get-show21': waiting ? { setUp: false } : { ready: true, setUp: true, startOver: true },
                'get-game-channel': waiting && { game: 'show21', setting: 'beta', channel: 'beta', phase: 'ready', ...waiting },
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

function shownText(view) {
    assert.equal(view.id('cards-pictures-row').hidden, true);
    return ['cards-status', 'cards-note', 'cards-blocked', 'cards-progress-text', 'cards-result', 'import-cards']
        .map(id => view.id(id)).filter(element => !element.hidden).map(element => element.textContent).join(' ');
}

test('Show 21 says that a long first server start is normal', async () => {
    let phase = 'server';
    const view = open(beta, 'en', () => ({ phase }));
    const notice = () => view.id('game-source-notice').textContent;
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(5000);
    assert.doesNotMatch(notice(), /few minutes/);
    await view.clock.advance(7000);
    assert.match(notice(), /The first launch can take a few minutes\./);
    phase = 'playing';
    await view.clock.advance(500);
    assert.doesNotMatch(notice(), /few minutes/);
    phase = 'idle';
    await view.clock.advance(500);
});

test('Show 21 0.1.2 shows no cards at all and keeps its offline note', async () => {
    const view = open(offline);
    await view.clock.advance(0);
    assert.equal(view.id('cards-panel').hidden, true);
    assert.equal(view.id('cards-unavailable').hidden, true);
    assert.equal(view.id('cards-download').hidden, true);
    assert.equal(view.id('unlock-all-cards-row').hidden, true);
    // Every card control sits in that one panel.
    for (const id of ['cards-title', 'cards-note', 'import-cards', 'cancel-card-import', 'unlock-all-cards'])
        assert.equal(view.id('cards-panel').contains(view.id(id)), true, id);
    assert.equal(view.id('offline-demo').hidden, false);
    assert.equal(view.id('start-over').hidden, true);
    view.id('import-cards').click();
    await view.clock.advance(0);
    assert.equal(view.send('start-card-import').length, 0);
});

test('Show 21 shows no cards while it is not known which version is installed', async () => {
    const view = open(undefined);
    await view.clock.advance(0);
    assert.equal(view.id('cards-panel').hidden, true);
    assert.equal(view.id('cards-download').hidden, true);
});

test('Show 21 with Diamond Dynasty offers the cards and drops the offline note', async () => {
    const view = open(beta);
    await view.clock.advance(0);
    assert.equal(view.id('cards-panel').hidden, false);
    assert.equal(view.id('cards-download').hidden, false);
    assert.equal(view.id('cards-unavailable').hidden, true);
    assert.equal(view.id('unlock-all-cards-row').hidden, true);
    assert.equal(view.id('import-cards').disabled, false);
    assert.equal(view.id('import-cards').textContent, 'Download special cards');
    assert.match(view.id('cards-note').textContent, /card list.*2 to 3 minutes/i);
    assert.equal(view.id('offline-demo').hidden, true);
    assert.equal(view.id('start-over').hidden, true);
});

test('Show 21 goes back to no cards when the offline version is restored', async () => {
    const view = open({ ...beta, busy: true, page: 1, total: 125 });
    await view.clock.advance(0);
    assert.equal(view.id('cards-panel').hidden, false);
    view.setCards(offline);
    await view.clock.advance(250);
    assert.equal(view.id('cards-panel').hidden, true);
    assert.equal(view.id('offline-demo').hidden, false);
});

test('Show 21 confirms, counts pages and finishes without waiting for pictures', async () => {
    const view = open(beta);
    await view.clock.advance(0);
    view.id('import-cards').click();
    await view.clock.advance(0);
    const box = view.id('message-box');
    const question = box.querySelector('.mb-content').textContent;
    assert.match(question, /2 to 3 minutes.*keep using.*cancel.*continues/i);
    assert.doesNotMatch(question, pictureWords);
    assert.equal(view.send('start-card-import').length, 0);
    const progress = page => ({ ...beta, busy: true, wanted: true, page, total: 125 });
    view.setCards({ ...beta, busy: true, wanted: true, page: 0, total: 0 });
    box.querySelectorAll('button')[1].click();
    await view.clock.advance(0);
    assert.equal(view.send('start-card-import')[0].payload.game, 'show21');
    assert.match(view.id('cards-progress-text').textContent, /Preparing/);
    assert.equal(view.id('cancel-card-import').hidden, false);

    view.setCards(progress(24));
    await view.clock.advance(250);
    await view.clock.advance(750);
    view.setCards(progress(25));
    await view.clock.advance(250);
    assert.match(view.id('cards-progress-text').textContent, /Page 25 of 125 · about 2 min left/);
    assert.equal(view.id('cards-progress').getAttribute('value'), '25');
    assert.equal(view.id('cards-progress').getAttribute('max'), '125');

    // The last page is in, the importer is still writing: no word about pictures.
    view.setCards(progress(125));
    await view.clock.advance(250);
    assert.match(view.id('cards-progress-text').textContent, /Page 125 of 125/);
    assert.doesNotMatch(shownText(view), pictureWords);

    view.setCards({ ...beta, page: 125, total: 125, result: 'complete', cards: 3115, date: '2026-12-26' });
    await view.clock.advance(250);
    assert.equal(view.id('cards-progress-row').hidden, true);
    assert.match(view.id('cards-status').textContent, /Imported 3,115 cards on 26 Dec 2026/);
    assert.equal(view.id('cards-result').hidden, true);
    assert.equal(view.id('cancel-card-import').hidden, true);
    assert.equal(view.id('import-cards').textContent, 'Download special cards');
    assert.doesNotMatch(shownText(view), pictureWords);
});

for (const [result, message] of [['network', /connection failed.*finished pages are kept/i],
    ['canceled', /canceled.*finished pages are kept/i]]) {
    test('Show 21 keeps finished pages and can go on after: ' + result, async () => {
        const view = open({ ...beta, busy: true, wanted: true, page: 40, total: 125 });
        await view.clock.advance(0);
        if (result === 'canceled') {
            view.id('cancel-card-import').click();
            await view.clock.advance(0);
            assert.equal(view.send('cancel-card-import')[0].payload.game, 'show21');
        }
        view.setCards({ ...beta, page: 40, total: 125, result });
        await view.clock.advance(250);
        assert.match(view.id('cards-result').textContent, message);
        assert.doesNotMatch(shownText(view), pictureWords);
        assert.equal(view.id('import-cards').disabled, false);
    });
}

test('Show 21 cards wait while the game runs and pause for it', async () => {
    const view = open({ ...beta, blocked: 'playing' });
    await view.clock.advance(0);
    assert.equal(view.id('import-cards').disabled, true);
    assert.match(view.id('cards-blocked').textContent, /stop the game/i);
    const paused = open({ ...beta, paused: true, wanted: true });
    await paused.clock.advance(0);
    assert.equal(paused.id('import-cards').disabled, true);
    assert.equal(paused.id('show21').querySelector('.nav-card-status').textContent, 'Cards paused');
});

test('Show 21 never mentions pictures in any language', async () => {
    let english;
    for (const language of ['en', 'fr', 'es', 'ru']) {
        const view = open(beta, language);
        await view.clock.advance(0);
        const note = view.id('cards-note').textContent;
        assert.match(note, /2.*3/, language);
        if (language === 'en') english = note;
        else assert.notEqual(note, english, language);
        view.id('import-cards').click();
        await view.clock.advance(0);
        assert.doesNotMatch(view.id('message-box').querySelector('.mb-content').textContent, pictureWords, language);
        for (const result of ['network', 'canceled', 'failed', 'serverRunning', 'complete']) {
            const ended = open({ ...beta, page: 125, total: 125, result, log: 'fixture.log' }, language);
            await ended.clock.advance(0);
            assert.doesNotMatch(shownText(ended), pictureWords, language + ' ' + result);
        }
    }
});

for (const [newService, words] of [[true, /^This beta adds Diamond Dynasty/], [false, /^Tech demo: offline Exhibition/]]) {
    test('A new Show 21 player reads what the waiting version brings: ' + (newService ? 'Diamond Dynasty' : 'offline'), async () => {
        const view = open(offline, 'en', null, { newService });
        await view.clock.advance(0);
        assert.match(view.id('offline-demo').textContent, words);
        view.id('setup-open').click();
        await view.clock.advance(0);
        assert.match(view.id('setup-lede').textContent.replace(/^.*?install folder\. /, ''), words);
    });
}
