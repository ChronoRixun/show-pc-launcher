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
                    features: { preview: true, runtimeChannel: true }, commands: { status: 'get-show26', play: 'play-show26', playStatus: 'get-show26-play' } }],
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
    folder: 'Q:\\progress', ...extra });
const offer = 'Progress from 24 December was found on this PC. Put it back?';
const settle = async (view, ticks = 6) => { for (let i = 0; i < ticks; i++) await view.clock.advance(250); };

test('Show 26 offers the found progress on the game page until the player answers', async () => {
    const view = open(() => info({ offer: 'one' }));
    await settle(view);
    const panel = view.id('show26-progress-offer');
    assert.equal(panel.hidden, false);
    assert.equal(view.id('show26-progress-offer-text').textContent, offer);
    assert.match(panel.textContent, /You can only put it back before you play for the first time\./);
    view.id('game-settings-open').click();
    await settle(view);
    view.id('game-settings-back').click();
    await settle(view);
    assert.equal(panel.hidden, false);
    view.id('show26-progress-offer-later').click();
    assert.equal(panel.hidden, true);
    view.id('game-settings-open').click();
    await settle(view);
    assert.equal(view.id('show26-progress-put-back').hidden, false); // Settings still can
    view.id('game-settings-back').click();
    await settle(view);
    assert.equal(panel.hidden, true);
    assert.equal(view.boxes.length, 0);
    assert.equal(view.sent('put-back-show26-progress').length, 0);

    const next = open(() => info({ offer: 'one' })); // "Not now" isn't "never"
    await settle(next);
    assert.equal(next.id('show26-progress-offer').hidden, false);
});

test('Show 26 puts the offered progress back on a yes', async () => {
    let calls = 0, started = false;
    const view = open(() => started ? info({ busy: ++calls < 3, progress: calls >= 3 }) : info({ offer: 'one' }),
        { 'put-back-show26-progress': () => (started = true) });
    await settle(view);
    view.id('show26-progress-offer-yes').click();
    await settle(view);
    assert.deepEqual(view.sent('put-back-show26-progress').map(({ payload }) => payload.id), ['one']);
    assert.equal(view.id('show26-progress-offer').hidden, true);
    assert.equal(view.id('show26-progress-result').textContent, 'Your progress from 24 December is back.');
});

test('Show 26 keeps the offer and says why when the progress could not be put back', async () => {
    const view = open(() => info({ offer: 'one', result: 'space' }), { 'put-back-show26-progress': true });
    await settle(view);
    view.id('show26-progress-offer-yes').click();
    await settle(view);
    assert.equal(view.id('show26-progress-offer').hidden, false);
    assert.match(view.id('show26-progress-offer-text').textContent, /not enough free space\. Nothing was changed/);
    assert.equal(view.id('show26-progress-offer-yes').disabled, false);
});

test('Show 26 asks before the first Play while the offer is open', async () => {
    let back = false;
    const view = open(() => info(back ? { progress: true } : { offer: 'one' }),
        { 'put-back-show26-progress': () => (back = true), 'play-show26': true });
    await settle(view);
    view.answer(2); // Cancel
    view.id('play').click();
    await settle(view);
    assert.equal(view.boxes.length, 1);
    assert.equal(view.boxes[0].text, offer + ' You can only put it back before you play for the first time.');
    assert.equal(view.sent('play-show26').length, 0);
    view.answer(0); // Put it back, then play
    view.id('play').click();
    await settle(view);
    assert.equal(view.sent('put-back-show26-progress').length, 1);
    assert.equal(view.sent('play-show26').length, 1);

    const without = open(() => info({ offer: 'one' }), { 'play-show26': true });
    await settle(without);
    without.answer(1);
    without.id('play').click();
    await settle(without);
    assert.equal(without.sent('put-back-show26-progress').length, 0);
    assert.equal(without.sent('play-show26').length, 1);
});

test('Show 26 offers no old copy while the game brings a newer save back itself', async () => {
    let keeper = 'asking';
    const view = open(() => info({ progress: true, keeper }), { 'play-show26': true });
    await settle(view);
    const panel = view.id('show26-progress-offer');
    assert.equal(panel.hidden, true); // nobody knows yet: neither the offer nor the sentence
    keeper = 'waits';
    await settle(view);
    assert.equal(panel.hidden, false);
    assert.equal(view.id('show26-progress-offer-text').textContent,
        'Start MLB The Show 26 once first. It brings your last good save back by itself.');
    assert.equal(view.id('show26-progress-offer-choice').hidden, true);
    // Play asks nothing and puts nothing back.
    view.id('play').click();
    await settle(view);
    assert.equal(view.boxes.length, 0);
    assert.equal(view.sent('put-back-show26-progress').length, 0);
    assert.equal(view.sent('play-show26').length, 1);

    // The package answers that it doesn't: the offer as before.
    let old = { progress: true, keeper: 'asking' };
    const without = open(() => info(old));
    await settle(without, 2);
    old = { offer: 'one' };
    await settle(without);
    assert.equal(without.id('show26-progress-offer').hidden, false);
    assert.equal(without.id('show26-progress-offer-choice').hidden, false);
    assert.equal(without.id('show26-progress-offer-text').textContent, offer);
});

test('Show 26 waits for a slow answer about its save keeper, on the page, in Settings and before Play', async () => {
    let reply = () => info({ progress: true, keeper: 'asking' });
    const view = open(() => reply(), { 'play-show26': true });
    await settle(view);
    view.id('game-settings-open').click();
    await settle(view);
    assert.equal(view.id('show26-progress-put-back').hidden, true);
    reply = () => { throw new Error('busy'); }; // one failed request ends nothing
    await settle(view);
    reply = () => info({ progress: true, keeper: 'asking' });
    for (let i = 0; i < 30; i++) await view.clock.advance(1000);
    reply = () => info({ offer: 'one' });
    for (let i = 0; i < 6; i++) await view.clock.advance(1000);
    await settle(view);
    assert.equal(view.id('show26-progress-put-back').hidden, false);
    view.id('game-settings-back').click();
    await settle(view);
    assert.equal(view.id('show26-progress-offer').hidden, false);

    // Play pressed before the answer: it waits for it and then asks.
    let early = { progress: true, keeper: 'asking' };
    const play = open(() => info(early), { 'play-show26': true });
    await settle(play, 2);
    play.id('play').click();
    await settle(play, 2);
    assert.equal(play.sent('play-show26').length, 0);
    early = { offer: 'one' };
    await settle(play);
    assert.equal(play.boxes.length, 1);
    assert.match(play.boxes[0].text, /^Progress from 24 December was found/);
});

test('Show 26 settings list the copies and say where they are; with progress nothing can be put back', async () => {
    let progress = true;
    let lostSave = true;
    const view = open(() => info({ progress, copies: [{ ...copy, id: 'two', kind: 'crashed' }, { ...copy, lostSave }], result: 'newer' }),
        { 'put-back-show26-progress': true, 'open-show26-progress': true });
    await settle(view);
    assert.equal(view.id('show26-progress-offer').hidden, true);
    view.id('game-settings-open').click();
    await settle(view);
    assert.equal(view.id('show26-progress-row').hidden, false);
    assert.match(view.id('show26-progress-help').textContent, /delete this folder: Q:\\progress You can only put it back before you play for the first time\.$/);
    const options = [...view.id('show26-progress-copy').options].map(option => option.textContent);
    assert.equal(options.length, 2);
    assert.match(options[0], /24 December 2026.* · after a crash$/);
    assert.match(options[1], /24 December 2026.* · has a save that is missing now$/);
    // Readable without opening the list, whichever copy is chosen.
    assert.equal(view.id('show26-progress-copy').value, 'two');
    assert.equal(view.id('show26-progress-lost').hidden, false);
    assert.match(view.id('show26-progress-lost').textContent, /^24 December 2026.*: has a save that is missing now$/);
    assert.equal(view.id('show26-progress-put-back').hidden, true);
    view.id('show26-progress-folder').click();
    await settle(view);
    assert.equal(view.sent('open-show26-progress').length, 1);

    progress = lostSave = false;
    view.id('game-settings-back').click();
    await settle(view);
    view.id('game-settings-open').click();
    await settle(view);
    assert.equal(view.id('show26-progress-lost').hidden, true);
    assert.equal(view.id('show26-progress-lost').textContent, '');
    view.id('show26-progress-copy').value = 'one';
    view.id('show26-progress-put-back').click();
    await settle(view);
    assert.deepEqual(view.sent('put-back-show26-progress').map(({ payload }) => payload.id), ['one']);
    assert.match(view.id('show26-progress-result').textContent, /made with Show 26 version 0\.1\.18/);
});

test('Show 26 says once that an interrupted put-back did not replace what was played after it', async () => {
    let stays = true;
    const view = open(() => { const reply = info({ progress: true, ...(stays ? { stays } : {}) }); stays = false; return reply; });
    const toasts = [];
    view.window.showToast = (text, kind) => toasts.push(`${kind}: ${text}`);
    await settle(view);
    view.id('game-settings-open').click();
    await settle(view);
    assert.equal(toasts.join('; '), 'info: There is already progress in this setup, so nothing was changed.');
});

test('Show 26 settings without a copy explain when one is made', async () => {
    const view = open(() => info({ copies: [], progress: true }));
    await settle(view);
    view.id('game-settings-open').click();
    await settle(view);
    assert.equal(view.id('show26-progress-help').textContent, 'There are no copies yet. The launcher makes one after each session.');
    for (const name of ['select', 'folder', 'put-back']) assert.equal(view.id('show26-progress-' + name).hidden, true);
});

test('Show 26 selects the offered save and lets the player choose a settings-only copy', async () => {
    const empty = { ...copy, id: 'empty', made: made + 86400, empty: true };
    let reply = info({ copies: [empty, copy], preferred: 'one', offer: 'one' });
    const view = open(() => reply);
    await settle(view);
    assert.equal(view.id('show26-progress-offer-text').textContent, offer);
    view.id('game-settings-open').click();
    await settle(view);
    const select = view.id('show26-progress-copy');
    assert.equal(select.value, 'one');
    assert.match(select.options[0].textContent, / · only name and settings$/);
    reply = info({ copies: [empty], preferred: '' });
    view.id('game-settings-open').click();
    await settle(view);
    assert.equal(select.value, '');
    assert.equal(view.id('show26-progress-put-back').disabled, true);
    select.value = 'empty';
    select.dispatchEvent(new view.window.Event('change'));
    assert.equal(view.id('show26-progress-put-back').disabled, false);
});

test('Show 26 warns about uninstalling only inside a host folder', async () => {
    let reply = info({ program: 'Quiver Launcher' });
    const view = open(() => reply);
    await settle(view);
    view.id('game-settings-open').click();
    await settle(view);
    const warning = view.id('show26-progress-host');
    assert.ok(warning && !warning.hidden);
    assert.equal(warning.textContent, "This launcher is in Quiver Launcher's folder. If you uninstall it there, your MLB The Show 26 saves go too. The copies listed here stay.");
    reply = info({ program: 'RecompLauncher', copies: [] });
    view.id('game-settings-open').click();
    await settle(view);
    assert.equal(warning.textContent, "This launcher is in RecompLauncher's folder. If you uninstall it there, your MLB The Show 26 saves go too.");
    reply = info({});
    view.id('game-settings-open').click();
    await settle(view);
    assert.equal(warning.hidden, true);
    assert.equal(view.boxes.length, 0);
});
