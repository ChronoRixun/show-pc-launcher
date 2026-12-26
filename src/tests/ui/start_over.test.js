const assert = require('node:assert/strict');
const { page, test, tests } = require('./harness');

const folder = 'Q:\\Synthetic Profile\\é\\progress';

function open({ game = 'show23', status = {}, start = { status: 'running' },
    outcome = { status: 'done', folder } } = {}) {
    const requests = [];
    const version = game.slice(4, 6);
    const desc = {
        key: game, displayName: 'MLB The Show ' + version, features: { preview: game === 'show26' },
        commands: { status: 'game-status', playStatus: 'game-play' }
    };
    const replies = {
        'get-games': [desc],
        'get-settings': { game, language: 'en', playerName: 'Player' },
        'get-launcher-update': { enabled: false },
        'game-status': { ready: true, setUp: true, startOver: true, modsKnown: true, ...status },
        'game-play': { phase: 'idle' },
        'get-close-work': {},
        'start-over': start,
        'get-start-over': outcome,
        'open-folder': true
    };
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'ui/message-box.js', 'app/mods-view.js',
            'app/launcher-update.js', 'app/game-channel-view.js', 'app/main.js'],
        backend: { handle(command, payload) {
            requests.push({ command, payload: payload && { ...payload } });
            return replies[command] ?? null;
        } }
    });
    const id = name => view.document.getElementById(name);
    const sent = name => requests.filter(item => item.command === name);
    const buttons = () => id('message-box').querySelectorAll('button');
    return { ...view, id, sent, buttons };
}

async function ready(view) {
    for (let i = 0; i < 6; i++) await view.clock.advance(0);
}

async function prompt(view) {
    await ready(view);
    view.id('game-more').click();
    await ready(view);
    view.id('start-over').click();
    await ready(view);
    view.window.FocusNav.sync();
}

test('start over: appears only with finished setup and a supported game capability', async () => {
    for (const game of ['show20', 'show23', 'show24', 'show26', 'show21', 'show22', 'show24intl']) {
        const view = open({ game });
        await ready(view);
        assert.equal(view.id('start-over').hidden, ['show21', 'show22', 'show24intl'].includes(game), game);
    }
    for (const status of [{ startOver: undefined }, { startOver: false },
        { ready: false, setUp: false }, { gameMissing: true }]) {
        const view = open({ status });
        await ready(view);
        assert.equal(view.id('start-over').hidden, true);
    }
});

test('start over: busy is visible with a reason and cannot open the question', async () => {
    for (const status of [{ startOverBusy: true }, { runtimeInUse: true }, { cardImporting: true }]) {
        const view = open({ status });
        await ready(view);
        view.id('game-more').click();
        await ready(view);
        assert.equal(view.id('start-over').hidden, false);
        assert.equal(view.id('start-over').disabled, true);
        assert.match(view.id('start-over-busy').textContent, /wait for play/i);
        view.id('start-over').click();
        assert.equal(view.sent('start-over').length, 0);
        assert.equal(view.id('message-box').classList.contains('visible'), false);
    }
});

test('start over: Cancel is focused and Cancel, Escape and closing send no request', async () => {
    for (const dismiss of ['button', 'escape', 'close']) {
        const view = open();
        await prompt(view);
        assert.equal(view.document.activeElement, view.buttons()[0]);
        assert.equal(view.buttons()[0].textContent, 'Cancel');
        assert.equal(view.id('message-box-title').textContent, 'Start over in Diamond Dynasty?');
        if (dismiss === 'button') view.buttons()[0].click();
        else if (dismiss === 'escape') {
            view.document.activeElement.dispatchEvent(new view.window.KeyboardEvent('keydown',
                { key: 'Escape', bubbles: true, cancelable: true }));
        } else await view.window.requestLauncherClose();
        await ready(view);
        assert.equal(view.id('message-box').classList.contains('visible'), false);
        assert.equal(view.sent('start-over').length, 0);
        assert.equal(view.sent('get-start-over').length, 0);
        assert.equal(view.id('start-over-result').hidden, true);
    }
});

test('start over: uses the warning for the selected game', async () => {
    for (const [game, text] of [['show20', /team, cards, Stubs, packs, level/], ['show23', /online records/],
        ['show24', /team with its name and uniforms/], ['show26', /bats you earned in Diamond Dynasty/]]) {
        const view = open({ game });
        await prompt(view);
        assert.match(view.id('message-box-content').textContent, text);
        assert.match(view.id('message-box-content').textContent, new RegExp('MLB The Show ' + game.slice(4)));
        view.buttons()[0].click();
        await ready(view);
    }
});

test('start over: confirms once, polls, then shows the progress folder', async () => {
    const view = open({ game: 'show26' });
    await prompt(view);
    view.buttons()[1].click();
    await ready(view);
    assert.deepEqual(view.sent('start-over').map(item => item.payload), [{ game: 'show26' }]);
    assert.match(view.id('start-over-status').textContent, /Setting aside/);
    assert.equal(view.id('play').disabled, true);
    await view.clock.advance(300);
    await ready(view);
    assert.equal(view.sent('get-start-over').length, 1);
    assert.equal(view.id('start-over-status').textContent, 'Done. The next Play starts a new Diamond Dynasty.');
    assert.equal(view.id('start-over-path').textContent, folder);
    assert.equal(view.id('start-over-logs').hidden, true);
    view.id('start-over-folder').click();
    await ready(view);
    assert.deepEqual(view.sent('open-folder').map(item => item.payload), [{ game: 'show26', kind: 'start-over' }]);
    view.id('play').click();
    await ready(view);
    assert.equal(view.id('start-over-result').hidden, true, 'the result ends with the next Play');
});

test('start over: distinguishes no progress, a refusal and an unconfirmed result', async () => {
    for (const [outcome, message] of [
        [{ status: 'nothingToReset', folder }, 'There was no progress to set aside.'],
        [{ status: 'error', error: 'Starting over stopped halfway. Nothing was deleted.', folder },
            'Starting over stopped halfway. Nothing was deleted.'],
        [{ status: 'unconfirmed', folder }, 'Starting over could not be done or could not be confirmed.']
    ]) {
        const view = open({ outcome });
        await prompt(view);
        view.buttons()[1].click();
        await ready(view);
        await view.clock.advance(300);
        assert.equal(view.id('start-over-status').textContent, message);
        const unsure = outcome.status === 'unconfirmed';
        assert.equal(view.id('start-over-folder').hidden, outcome.status === 'nothingToReset');
        assert.equal(view.id('start-over-logs').hidden, !unsure);
        if (unsure) {
            view.id('start-over-logs').click();
            await ready(view);
            assert.equal(view.sent('open-logs').length, 1);
        }
        assert.equal(view.sent('start-over').length, 1);
    }
});

test('start over: all four languages have every new string', async () => {
    const view = open();
    await ready(view);
    const keys = ['menu', 'title', 'warning', 'warning20', 'warning24', 'warning26', 'confirm', 'busy', 'running',
        'done', 'nothingToReset', 'unavailable', 'unconfirmed', 'openFolder', 'openLogs', 'folderUnavailable'];
    const i18n = view.window.LauncherI18n;
    const values = { game: 'Fixture Game' };
    const english = keys.map(key => i18n.t('startOver.' + key, values));
    for (const language of ['en', 'es', 'fr', 'ru']) {
        i18n.setLanguage(language);
        keys.forEach((key, index) => {
            const text = i18n.t('startOver.' + key, values);
            assert.notEqual(text, 'startOver.' + key);
            if (language !== 'en') assert.notEqual(text, english[index], language + ' ' + key);
            if (language === 'es') assert.doesNotMatch(text, /lanzador/i);
            if (key.startsWith('warning')) assert.match(text, /Fixture Game/);
        });
    }
});

if (require.main === module) {
    (async () => {
        for (const { name, run } of tests) {
            await run();
            console.log('ok ' + name);
        }
        console.log(tests.length + ' tests passed');
    })().catch(error => {
        console.error(error);
        process.exitCode = 1;
    });
}
