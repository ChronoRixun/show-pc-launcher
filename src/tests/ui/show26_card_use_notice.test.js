const assert = require('node:assert/strict');
const { page, test } = require('./harness');

const show26 = {
    key: 'show26', displayName: 'MLB The Show 26', state: 'setUp',
    features: { preview: true },
    commands: {
        status: 'get-show26', play: 'play-show26', playStatus: 'get-show26-play',
        cards: 'fetch-show26-cards', cardsStatus: 'get-show26-cards', cancelCards: 'cancel-show26-cards'
    }
};

function open(status, replies) {
    const requests = [];
    const commands = {
        'get-games': [show26],
        'get-settings': { language: 'en' },
        'get-launcher-update': { enabled: false },
        'get-show26': status,
        ...replies
    };
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/launcher-update.js', 'app/main.js'],
        backend: { handle(command, payload) {
            requests.push({ command, payload });
            const reply = commands[command];
            return typeof reply === 'function' ? reply(payload) : (reply ?? null);
        } }
    });
    return { ...view, id: name => view.document.getElementById(name), requests };
}

test('Show 26 translates every imported-card notice and renders card names and unknown reasons as text', async () => {
    const first = '<b>Éva M. Sample</b>';
    const second = 'Álvaro C. Example';
    const unknown = '<img src=x> ' + 'é'.repeat(188);
    const cases = [
        [{ reason: 'duplicate', first, second }, 'duplicate', `${first} and ${second} have the same local number`, 'support'],
        [{ reason: 'unreadable' }, 'unreadable', 'the list could not be read', 'retry'],
        [{ reason: 'damaged' }, 'damaged', 'the list is damaged or cut off', 'retry'],
        [{ reason: 'saveMismatch' }, 'saveMismatch', 'the list does not fit the cards in the save', 'support'],
        [{ reason: 'unsupported' }, 'unsupported', 'the list has data that the server does not understand', 'support'],
        [{ reason: 'unknown', first: unknown }, null, unknown, 'support']
    ];
    for (const language of ['en', 'fr', 'es', 'ru']) {
        let reply = { phase: 'playing', busy: true };
        const view = open({ ready: true, setUp: true }, {
            'get-settings': { language },
            'play-show26': true,
            'get-show26-play': () => reply
        });
        await view.clock.advance(0);
        view.id('play').click();
        await view.clock.advance(0);
        const banner = view.id('show26-card-use-notice');
        assert.ok(banner && banner.hidden, 'notice exists and starts hidden');
        const { t } = view.window.LauncherI18n;
        for (const [notice, key, english, advice] of cases) {
            reply.cardUseNotice = notice;
            await view.clock.advance(250);
            const reason = key ? t('cardUseNotice.' + key, { first, second }) : english;
            const tip = t('cardUseNotice.' + advice);
            const englishTip = advice === 'retry' ? 'Import the cards again.' :
                'Importing again may not help. Save the logs on the Support page and ask for help.';
            const englishText = `Your imported cards couldn't be used in this game: ${english}. You still have the game's own cards and the imported cards you already own. ${englishTip}`;
            assert.equal(banner.hidden, false);
            assert.equal(banner.textContent, t('cardUseNotice.message', { reason }) + ' ' + tip);
            if (language === 'en') assert.equal(banner.textContent, englishText);
            else {
                if (key) assert.notEqual(reason, english);
                assert.notEqual(tip, englishTip);
                assert.ok(!banner.textContent.startsWith("Your imported cards couldn't be used"));
            }
            if (key === 'duplicate') {
                assert.ok(banner.textContent.includes(first));
                assert.ok(banner.textContent.includes(second));
            }
            assert.equal(banner.children.length, 0, 'server text cannot create elements');
        }
        reply = { phase: 'idle' };
        await view.clock.advance(250);
    }
});

test('Show 26 keeps a card notice through Play and clears it after clean online startup or a successful import', async () => {
    const problem = { reason: 'unreadable' };
    let currentNotice;
    let play = { phase: 'idle' };
    let importResult = 'failed';
    const view = open({}, {
        'get-show26': () => ({ ready: true, setUp: true, cardUseNotice: currentNotice }),
        'play-show26': true,
        'get-show26-play': () => play,
        'fetch-show26-cards': () => {
            if (importResult === 'complete') currentNotice = undefined;
            return { busy: false, result: importResult };
        }
    });
    view.window.showMessageBox = async () => 1;
    await view.clock.advance(0);
    const banner = view.id('show26-card-use-notice');
    assert.ok(banner && banner.hidden, 'notice exists and starts hidden');
    play = { phase: 'preparing', busy: true };
    view.id('play').click();
    await view.clock.advance(0);
    assert.equal(banner.hidden, true);
    currentNotice = problem;
    play = { phase: 'playing', busy: true, cardUseNotice: problem };
    view.id('settings').focus();
    await view.clock.advance(250);
    assert.equal(banner.hidden, false);
    assert.ok(view.document.activeElement === view.id('settings'), 'notice keeps focus');
    play = { phase: 'idle', cardUseNotice: problem };
    await view.clock.advance(250);
    assert.equal(banner.hidden, false);

    play = { phase: 'playing', busy: true };
    view.id('show26-play-offline').click();
    await view.clock.advance(0);
    assert.equal(banner.hidden, false);
    play = { phase: 'idle' };
    await view.clock.advance(250);
    assert.equal(banner.hidden, false);

    play = { phase: 'preparing', busy: true };
    view.id('play').click();
    await view.clock.advance(0);
    assert.equal(banner.hidden, false);
    currentNotice = undefined;
    play = { phase: 'playing', busy: true, cardUseNotice: null };
    await view.clock.advance(250);
    assert.equal(banner.hidden, true);
    currentNotice = problem;
    play = { phase: 'idle', cardUseNotice: problem };
    await view.clock.advance(250);
    assert.equal(banner.hidden, false);

    view.id('show26-fetch-cards').click();
    await view.clock.advance(0);
    assert.equal(view.requests.filter(({ command }) => command === 'fetch-show26-cards').length, 1);
    assert.equal(banner.hidden, false);
    importResult = 'complete';
    view.id('show26-fetch-cards').click();
    await view.clock.advance(0);
    assert.equal(view.requests.filter(({ command }) => command === 'fetch-show26-cards').length, 2);
    assert.equal(banner.hidden, true);
});
