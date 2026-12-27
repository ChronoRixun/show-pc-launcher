// The bar for what comes after a Show 26 download: unpacking, then Prepare (docs/show26.md#multipart-updates).
const assert = require('node:assert/strict');
const { page, test } = require('./harness');

const show26 = {
    key: 'show26', displayName: 'MLB The Show 26', titleId: 'PPSA30630', playableVersion: '01.018.000', state: 'setUp',
    features: { preview: true, runtimeChannel: true },
    commands: {
        status: 'get-show26', setup: 'setup-show26', setupStatus: 'get-show26-setup', cancelSetup: 'cancel-show26-setup',
        play: 'play-show26', playStatus: 'get-show26-play', stopPlay: 'stop-show26-play'
    }
};
const version = '0.1.19';
const unpacking = (done, total = 1000) => ({ phase: 'unpacking', busy: true, work: { stage: 'unpacking', version, done, total } });
const preparing = (percent, step) => ({ phase: 'preparing', busy: true,
    work: { stage: 'preparing', version, ...(percent === undefined ? {} : { percent, step }) } });

// `now.info` is what get-game-channel answers, on top of an installed 0.1.18 and an offered 0.1.19.
function open(info, { status = { ready: true, setUp: true }, language = 'en', replies = {}, choice } = {}) {
    const now = { info };
    const requests = [];
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/launcher-update.js', 'app/game-channel-view.js', 'app/main.js'],
        backend: { handle(command, payload) {
            requests.push({ command, payload });
            if (command in replies) return typeof replies[command] === 'function' ? replies[command](payload, now) : replies[command];
            return ({
                'get-games': [show26],
                'get-settings': { language, playerName: 'Player' },
                'get-show26': status,
                'get-show26-play': { phase: 'idle' },
                'get-launcher-update': { enabled: false },
                'get-game-channel': { game: 'show26', setting: '', channel: 'beta', installed: '0.1.18', bundled: version,
                    latest: version, multipart: true, hasRun: true, busy: false, blocked: !!now.info.busy, error: '', missing: 0,
                    done: 0, total: 0, speed: 0, update: { kind: '', version: '' }, ...now.info },
                'update-show26-package': true, 'restore-show26-package': true, 'download-game-channel': true
            })[command] ?? null;
        } }
    });
    if (choice) view.window.showMessageBox = async (title, body, buttons) =>
        buttons.findIndex(button => (button.label || button) === choice);
    const id = name => view.document.getElementById(name);
    const show = async next => { now.info = next; await view.clock.advance(400); };
    return { ...view, id, now, show, sent: command => requests.filter(item => item.command === command) };
}

const bar = (view, id = 'show26-work') => {
    const node = view.id(id);
    assert.equal(node.getAttribute('role'), 'progressbar');
    return { hidden: node.hidden, moving: node.getAttribute('aria-busy') === 'true', percent: node.getAttribute('aria-valuenow'),
        width: node.querySelector('i').style.width || '' };
};
const at = percent => ({ hidden: false, moving: false, percent: String(percent), width: percent + '%' });
const moving = { hidden: false, moving: true, percent: null, width: '' };
const text = view => view.id('game-channel-status-show26').textContent;

test('show26 work: Update with a new package shows one bar with percent and step, then none', async () => {
    const view = open({ phase: 'ready' });
    await view.clock.advance(0);
    assert.equal(bar(view).hidden, true);
    view.now.info = preparing();
    view.id('settings-update-show26').click();
    await view.clock.advance(0);
    assert.deepEqual(bar(view), moving);
    for (const [percent, step, name] of [[1, 1, 'checking files'], [20, 2, 'copying files'],
        [48, 3, 'getting the game ready for your PC'], [99, 4, 'final check'], [100, 4, 'final check']]) {
        await view.show(preparing(percent, step));
        assert.deepEqual(bar(view), at(percent));
        assert.equal(text(view), `Preparing 0.1.19: ${percent}% · Step ${step} of 4: ${name}`);
    }
    await view.show({ phase: 'pending', trialVersion: version });
    assert.equal(bar(view).hidden, true);
    assert.equal(bar(view).percent, null);
});

test('show26 work: an older package gets a moving bar and never a number', async () => {
    const view = open({ phase: 'ready' });
    await view.clock.advance(0);
    view.now.info = preparing();
    view.id('settings-update-show26').click();
    for (let i = 0; i < 5; ++i) {
        await view.clock.advance(400);
        assert.deepEqual(bar(view), moving);
        assert.equal(text(view), 'Preparing the Show 26 package… This can take a few minutes.');
    }
});

test('show26 work: unpacking after the download has its own percent of the bytes', async () => {
    const view = open({ phase: 'available', missing: 1000 });
    await view.clock.advance(0);
    view.now.info = { phase: 'downloading', busy: true, done: 1000, total: 1000 };
    view.id('game-channel-download-show26').click();
    await view.clock.advance(0);
    assert.equal(text(view), 'Downloading 0.1.19: 100%');
    for (const [done, total, percent] of [[0, 0, 0], [0, 1000, 0], [559, 1000, 55], [1000, 1000, 100]]) {
        await view.show(unpacking(done, total));
        assert.equal(text(view), `Unpacking 0.1.19: ${percent}%`);
        assert.deepEqual(bar(view), at(percent));
    }
    await view.show({ phase: 'ready' });
    assert.equal(bar(view).hidden, true);
});

test('show26 work: an error in the middle takes the bar away and shows the reason', async () => {
    const view = open({ phase: 'ready' });
    await view.clock.advance(0);
    view.now.info = preparing(48, 3);
    view.id('settings-update-show26').click();
    await view.clock.advance(0);
    assert.deepEqual(bar(view), at(48));
    await view.show({ phase: 'error', error: 'Prepare failed: made-up reason.' });
    assert.equal(bar(view).hidden, true);
    assert.match(text(view), /Prepare failed: made-up reason\./);
});

test('show26 work: Restore names the version that Prepare works on', async () => {
    const view = open({ phase: 'up-to-date', restore: '0.1.17' });
    await view.clock.advance(0);
    view.now.info = { phase: 'preparing', busy: true, restore: '0.1.17', work: { stage: 'preparing', version: '0.1.17', percent: 30, step: 3 } };
    view.id('settings-restore-show26').click();
    await view.clock.advance(0);
    assert.match(text(view), /^Preparing 0\.1\.17: 30%/);
});

test('show26 work: a page loaded in the middle goes on with the bar to the end', async () => {
    const view = open(preparing(30, 3));
    await view.clock.advance(0);
    assert.deepEqual(bar(view), at(30));
    await view.show(preparing(60, 3));
    assert.deepEqual(bar(view), at(60));
    const before = view.sent('get-show26').length;
    await view.show({ phase: 'pending', trialVersion: version });
    assert.equal(bar(view).hidden, true);
    assert.ok(view.sent('get-show26').length > before, 'the game page reads the new state');
});

test('show26 work: the texts in Spanish, French and Russian', async () => {
    for (const [language, unpacked, prepared, old] of [
        ['es', 'Descomprimiendo 0.1.19: 55 %', 'Preparando 0.1.19: 48 % · Paso 3 de 4: adaptando el juego a tu PC', /Puede tardar unos minutos\.$/],
        ['fr', 'Décompression de 0.1.19 : 55 %', 'Préparation de 0.1.19 : 48 % · Étape 3 sur 4 : adaptation du jeu à votre PC', /Cela peut prendre quelques minutes\.$/],
        ['ru', 'Распаковка 0.1.19: 55%', 'Подготовка 0.1.19: 48% · Шаг 3 из 4: подготовка игры для вашего ПК', /Это может занять несколько минут\.$/]
    ]) {
        const view = open(unpacking(559), { language });
        await view.clock.advance(0);
        assert.equal(text(view), unpacked);
        await view.show(preparing(48, 3));
        assert.equal(text(view), prepared);
        await view.show(preparing());
        assert.match(text(view), old);
    }
});

test('show26 work: Update and play has the one bar above the pages, not a second one in the settings', async () => {
    const view = open({ phase: 'ready', update: { kind: 'ready', version } }, { choice: 'Update and play', replies: {
        'update-show26-package': (_, now) => { now.info = preparing(); return true; } } });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.until(() => view.sent('update-show26-package').length, 20000, 'Update');
    await view.clock.advance(400);
    assert.deepEqual(bar(view, 'game-update-progress'), moving);
    await view.show(preparing(48, 3));
    assert.deepEqual(bar(view, 'game-update-progress'), at(48));
    assert.equal(view.id('game-update-text').textContent, 'Preparing 0.1.19: 48% · Step 3 of 4: getting the game ready for your PC');
    assert.equal(bar(view).hidden, true);
    await view.show({ phase: 'error', error: 'Prepare failed: made-up reason.' });
    await view.clock.advance(400);
    assert.equal(bar(view, 'game-update-progress').hidden, true);
    assert.equal(bar(view, 'game-update-progress').moving, false);
});

test('show26 work: Set up shows unpacking and Prepare in its own bar', async () => {
    let reply = { busy: true, step: 2, done: 1000, total: 1000, work: unpacking(559).work };
    const view = open({ phase: 'idle' }, { status: { sourcePath: 'Q:\\app0' }, replies: {
        'setup-show26': () => reply, 'get-show26-setup': () => reply } });
    await view.clock.advance(0);
    view.id('setup-open').click();
    view.id('show26-setup-start').click();
    await view.clock.advance(0);
    const progress = () => view.id('unpack-progress').textContent;
    assert.equal(progress(), 'Unpacking 0.1.19: 55%');
    assert.deepEqual(bar(view, 'setup-pending'), at(55));
    reply = { busy: true, step: 3, work: preparing().work };
    await view.clock.advance(200);
    assert.equal(progress(), 'Preparing the Show 26 package… This can take a few minutes.');
    assert.deepEqual(bar(view, 'setup-pending'), moving);
    reply = { busy: true, step: 3, work: preparing(20, 2).work };
    await view.clock.advance(200);
    assert.equal(progress(), 'Preparing 0.1.19: 20% · Step 2 of 4: copying files');
    assert.deepEqual(bar(view, 'setup-pending'), at(20));
    reply = { busy: false, step: 3, message: 'Prepare failed: made-up reason.' };
    await view.clock.advance(200);
    assert.equal(view.id('setup-pending').hidden, true);
    assert.equal(progress(), '');
    assert.match(view.id('setup-status').textContent, /./);
});
