const assert = require('node:assert/strict');
const { page, test } = require('./harness');

const made = Date.UTC(2026, 11, 24, 18) / 1000;
const copy = { id: 'one', made, version: '0.1.18', kind: '' };

function open(progress, replies = {}) {
    const requests = [];
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/launcher-update.js', 'app/game-channel-view.js', 'app/main.js'],
        backend: { handle(command, payload) {
            requests.push({ command, payload });
            if (command === 'get-show26-progress') return progress();
            if (command in replies) return typeof replies[command] === 'function' ? replies[command](payload) : replies[command];
            return ({
                'get-games': [{ key: 'show26', displayName: 'MLB The Show 26', state: 'setUp',
                    features: { preview: true, runtimeChannel: true }, commands: { status: 'get-show26', playStatus: 'get-show26-play' } }],
                'get-settings': { language: 'en', playerName: 'Player' },
                'get-show26': { ready: true, setUp: true },
                'get-show26-play': { phase: 'idle' },
                'get-show26-render-size': { value: 'full', sizes: ['full'] },
                'get-launcher-update': { enabled: false }
            })[command] ?? null;
        } }
    });
    const boxes = [];
    let answer = 0;
    view.window.showMessageBox = async (title, text, buttons) => { boxes.push({ title, text, buttons }); return answer; };
    return { ...view, id: name => view.document.getElementById(name), boxes, answer: value => { answer = value; },
        sent: name => requests.filter(({ command }) => command === name) };
}

const info = extra => ({ copies: [copy], setUp: true, progress: false, busy: false, blocked: false, result: '', message: '',
    folder: 'Q:\\progress', token: 'now', ...extra });

test('Show 26 asks once whether to put back the progress it found, and remembers a no', async () => {
    let refused = false;
    const view = open(() => info(refused ? {} : { offer: 'one' }), { 'refuse-show26-progress': () => (refused = true) });
    await view.clock.advance(0);
    assert.equal(view.boxes.length, 1);
    assert.equal(view.boxes[0].text, 'Progress from 24 December was found on this PC. Put it back?');
    assert.deepEqual(view.sent('refuse-show26-progress').map(({ payload }) => payload.id), ['one']);
    assert.equal(view.sent('put-back-show26-progress').length, 0);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    view.id('game-settings-back').click();
    await view.clock.advance(400);
    assert.equal(view.boxes.length, 1);
});

test('Show 26 puts the offered progress back on a yes', async () => {
    let calls = 0, started = false;
    const view = open(() => started ? info({ busy: ++calls < 3, progress: calls >= 3 }) : info({ offer: 'one' }),
        { 'put-back-show26-progress': () => (started = true) });
    view.answer(1);
    await view.clock.advance(0);
    await view.clock.advance(250);
    await view.clock.advance(250);
    await view.clock.advance(250);
    assert.deepEqual(view.sent('put-back-show26-progress').map(({ payload }) => payload.id), ['one']);
    assert.equal(view.sent('refuse-show26-progress').length, 0);
    assert.equal(view.boxes.length, 1);
    assert.equal(view.id('show26-progress-result').textContent, 'Your progress from 24 December is back.');
});

test('Show 26 settings list the copies, say where they are and ask before replacing progress', async () => {
    let result = '';
    const answers = ['ask', 'ask', 'newer'];
    const view = open(() => info({ progress: true, result, copies: [{ ...copy, id: 'two', kind: 'crashed' }, copy] }),
        { 'put-back-show26-progress': () => { result = answers.shift(); return true; }, 'open-show26-progress': true });
    await view.clock.advance(0);
    assert.equal(view.boxes.length, 0);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    assert.equal(view.id('show26-progress-row').hidden, false);
    assert.match(view.id('show26-progress-help').textContent, /delete this folder: Q:\\progress/);
    const options = [...view.id('show26-progress-copy').options].map(option => option.textContent);
    assert.equal(options.length, 2);
    assert.match(options[0], /24 December 2026.* · after a crash$/);
    view.id('show26-progress-folder').click();
    view.id('show26-progress-copy').value = 'one';
    const press = async () => {
        view.id('show26-progress-put-back').click();
        for (let i = 0; i < 4; i++) await view.clock.advance(250);
    };
    await press();
    assert.match(view.boxes[0].text, /Your current progress is kept as a copy too/);
    assert.deepEqual(view.sent('put-back-show26-progress').map(({ payload }) => payload.id + payload.replace), ['one']);
    view.answer(1);
    await press();
    assert.deepEqual(view.sent('put-back-show26-progress').slice(1).map(({ payload }) => payload.id + payload.replace),
        ['one', 'onenow']);
    assert.match(view.id('show26-progress-result').textContent, /made with Show 26 version 0\.1\.18/);
    assert.equal(view.sent('open-show26-progress').length, 1);
});

test('Show 26 does not ask on another page, and not again after a yes that failed', async () => {
    let release;
    const late = open(() => new Promise(resolve => { release = () => resolve(info({ offer: 'one' })); }));
    await late.clock.advance(0);
    late.id('settings').click();
    release();
    await late.clock.advance(0);
    assert.equal(late.boxes.length, 0);

    const view = open(() => info({ offer: 'one', result: 'space' }), { 'put-back-show26-progress': true });
    view.answer(1);
    for (let i = 0; i < 8; i++) await view.clock.advance(250);
    assert.equal(view.boxes.length, 1);
    assert.equal(view.sent('put-back-show26-progress').length, 1);
});

test('Show 26 settings without a copy explain when one is made', async () => {
    const view = open(() => info({ copies: [], progress: true }));
    await view.clock.advance(0);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    assert.equal(view.id('show26-progress-help').textContent, 'There are no copies yet. The launcher makes one after each session.');
    for (const name of ['select', 'folder', 'put-back']) assert.equal(view.id('show26-progress-' + name).hidden, true);
});
