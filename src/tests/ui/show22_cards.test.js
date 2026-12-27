const assert = require('node:assert/strict');
const { page, test } = require('./harness');

// What the launcher sends while card_pictures is off in show22.cpp, and what it sends with it on.
const listOnly = { cardImport: true, setupPackages: false, cardPictures: false };
const withPictures = { cardImport: true, setupPackages: false };
const beta = { supported: true };
const offline = { supported: false, blocked: 'unsupported' };
const pictureWords = /picture|image|imagen|imágenes|изображени/i;

function open(cards, { features = listOnly, language = 'en', play = null, waiting = null } = {}) {
    const calls = [];
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/launcher-update.js', 'ui/message-box.js', ...(waiting ? ['app/game-channel-view.js'] : []), 'app/main.js'],
        backend: { handle(command, payload) {
            calls.push({ command, payload });
            return {
                'get-settings': { language, playerName: 'Player' },
                'get-games': [{ key: 'show22', displayName: 'MLB The Show 22', updateVersion: '',
                    features: { ...features, versions: !!waiting }, commands: { status: 'get-show22', ...(play ? { play: 'play-show22', playStatus: 'get-play', stopPlay: 'stop-play' } : {}) } }],
                'get-play': play && play(),
                'play-show22': true,
                'get-show22': waiting ? { setUp: false } : { ready: true, setUp: true, startOver: true },
                'get-game-channel': waiting && { game: 'show22', setting: 'beta', channel: 'beta', phase: 'ready', ...waiting },
                'get-card-import': cards,
                'start-card-import': 'started'
            }[command];
        } }
    });
    return { ...view, id: id => view.document.getElementById(id),
        send: command => calls.filter(call => call.command === command) };
}

function shownText(view) {
    return ['cards-status', 'cards-note', 'cards-blocked', 'cards-progress-text', 'cards-pictures-row', 'cards-result', 'import-cards']
        .map(id => view.id(id)).filter(element => !element.hidden).map(element => element.textContent).join(' ');
}

test('Show 22 0.1.2 and 0.1.3 show no cards at all and keep the offline note', async () => {
    for (const cards of [offline, undefined]) {
        const view = open(cards);
        await view.clock.advance(0);
        assert.equal(view.id('cards-panel').hidden, true);
        assert.equal(view.id('cards-unavailable').hidden, true);
        assert.equal(view.id('start-over').hidden, true);
        view.id('import-cards').click();
        await view.clock.advance(0);
        assert.equal(view.send('start-card-import').length, 0);
        if (cards) assert.match(view.id('offline-demo').textContent, /^Early version: plays offline/);
    }
});

test('Show 22 with Diamond Dynasty offers the card list and drops the offline note', async () => {
    const view = open(beta);
    await view.clock.advance(0);
    assert.equal(view.id('cards-panel').hidden, false);
    assert.equal(view.id('cards-download').hidden, false);
    assert.equal(view.id('offline-demo').hidden, true);
    assert.equal(view.id('start-over').hidden, true);
    assert.equal(view.id('import-cards').textContent, 'Download special cards');
    assert.match(view.id('cards-note').textContent, /card list.*2 to 3 minutes/i);
    view.id('import-cards').click();
    await view.clock.advance(0);
    const box = view.id('message-box');
    assert.match(box.querySelector('.mb-content').textContent, /2 to 3 minutes.*keep using.*cancel.*continues/i);
    box.querySelectorAll('button')[1].click();
    await view.clock.advance(0);
    assert.equal(view.send('start-card-import')[0].payload.game, 'show22');
});

test('Show 22 never mentions pictures while its importer downloads none', async () => {
    for (const language of ['en', 'fr', 'es', 'ru']) {
        for (const cards of [beta, { ...beta, busy: true, wanted: true, page: 127, total: 127 },
            ...['network', 'canceled', 'failed', 'serverRunning', 'complete'].map(result => ({ ...beta, page: 127, total: 127, result, log: 'fixture.log' }))]) {
            const view = open(cards, { language });
            await view.clock.advance(250);
            assert.equal(view.id('cards-pictures-row').hidden, true);
            assert.doesNotMatch(shownText(view), pictureWords, language + ' ' + (cards.result || cards.busy));
        }
    }
});

test('Switched on, card pictures bring their progress and the button for the missing ones', async () => {
    const running = open({ ...beta, busy: true, wanted: true, page: 127, total: 127, pictures: 200, pictureTotal: 1116 }, { features: withPictures });
    await running.clock.advance(250);
    assert.equal(running.id('cards-pictures-row').hidden, false);

    const view = open({ ...beta, cards: 3152, date: '2026-12-24', missingPictures: 301 }, { features: withPictures });
    await view.clock.advance(0);
    assert.equal(view.id('import-cards').textContent, 'Download the missing pictures');
    assert.match(view.id('cards-result').textContent, /cards are ready to use\. Pictures still missing: 301/);
    assert.doesNotMatch(view.id('cards-note').textContent, /2 to 3 minutes/); // that is the card list alone
    view.id('import-cards').click();
    await view.clock.advance(0);
    assert.equal(view.send('start-card-import')[0].payload.game, 'show22');

    const first = open(beta, { features: withPictures });
    await first.clock.advance(0);
    first.id('import-cards').click();
    await first.clock.advance(0);
    assert.doesNotMatch(first.id('message-box').querySelector('.mb-content').textContent, /2 to 3 minutes/);
});

test('Show 22 says that a long first server start is normal', async () => {
    let phase = 'server';
    const view = open(beta, { play: () => ({ phase }) });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(5000);
    assert.doesNotMatch(view.id('game-source-notice').textContent, /few minutes/);
    await view.clock.advance(7000);
    assert.match(view.id('game-source-notice').textContent, /The first launch can take a few minutes\./);
    phase = 'idle';
    await view.clock.advance(500);
});

for (const [newService, words] of [[true, /^This beta adds Diamond Dynasty/], [false, /^Early version: plays offline/]]) {
    test('A new Show 22 player reads what the waiting version brings: ' + (newService ? 'Diamond Dynasty' : 'offline'), async () => {
        const view = open(offline, { waiting: { newService } });
        await view.clock.advance(0);
        assert.match(view.id('offline-demo').textContent, words);
    });
}
