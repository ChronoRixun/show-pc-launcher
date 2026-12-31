const assert = require('node:assert/strict');
const { page, test } = require('./harness');

// Update notices on the tiles and "Update and play" (docs/game-channel.md#update-notice), against a
// fake backend that keeps one game channel's state the way game_channel_commands.cpp reports it.

const show23 = {
    key: 'show23', displayName: 'MLB The Show 23', titleId: 'CUSA35521', state: 'setUp',
    art: { card: 'show23-card.png', banner: 'show23-banner.png' },
    features: { cardImport: true, mods: true, unlockAllCards: true, removeCopy: true, versions: true, matchData: true, versus: true },
    commands: {
        status: 'get-show23', setup: 'setup-show23', setupStatus: 'get-setup-inputs', cancelSetup: 'cancel-setup',
        play: 'play-show23', playStatus: 'get-play', stopPlay: 'stop-play', verify: 'verify-show23',
        verifyStatus: 'get-verify', repair: 'repair-runtime', changeRuntime: 'change-runtime', runtimeStatus: 'get-runtime-repair'
    }
};
const show24 = {
    key: 'show24', displayName: 'MLB The Show 24', titleId: 'CUSA43942', playableVersion: '1.00', state: 'setUp',
    art: { card: 'show24-card.png', banner: 'show23-banner.png', thumb: 'show24-thumb.png' },
    features: { cardImport: true, mods: true, unlockAllCards: true, versions: false, versus: false, runtimeChannel: true },
    commands: {
        status: 'get-show24', setup: 'setup-show24', setupStatus: 'get-show24-setup', cancelSetup: 'cancel-show24-setup',
        play: 'play-show24', playStatus: 'get-show24-play', stopPlay: 'stop-show24-play', verify: 'verify-show24',
        verifyStatus: 'get-show24-verify', repair: 'repair-show24-runtime', changeRuntime: 'change-show24-runtime',
        runtimeStatus: 'get-show24-runtime-repair'
    }
};
const show26 = {
    key: 'show26', displayName: 'MLB The Show 26', titleId: 'PPSA30630', playableVersion: '01.018.000', state: 'setUp',
    features: { preview: true, versus: false, runtimeChannel: true },
    commands: {
        status: 'get-show26', setup: 'setup-show26', setupStatus: 'get-show26-setup', cancelSetup: 'cancel-show26-setup',
        play: 'play-show26', playStatus: 'get-show26-play', stopPlay: 'stop-show26-play',
        verify: 'verify-show26', verifyStatus: 'get-show26-verify',
        cards: 'fetch-show26-cards', cardsStatus: 'get-show26-cards', cancelCards: 'cancel-show26-cards'
    }
};
const idleVersus = { supported: true, capability: 1, checking: false, blocked: '', playPhase: 'idle', phase: 'idle', role: '',
    error: '', errorPart: '', protocol: 2, port: 3450, fingerprint: '', addresses: [], outcome: '', playResult: '' };

// One game's channel: `notice` is what the last check left ("available", "ready", "needsLauncher" or
// ""), `live` whether this session holds the offer (else Update and play checks again first).
function channelModel(game, options = {}) {
    const model = {
        game, active: '0.2.9', offered: '0.2.10', minLauncher: '', notice: 'available', live: false, due: false,
        downloaded: false, activated: false, downloading: 0, cancelRequested: false, canceled: false,
        downloadError: '', activationError: '', size: 3 * 1024 * 1024, checks: [], ...options
    };
    model.info = () => {
        const busy = model.downloading > 0;
        const phase = busy ? 'downloading' : model.downloadError ? 'error' : model.activated ? 'up-to-date' :
            model.downloaded ? 'ready' : model.live ? 'available' : 'idle';
        const kind = model.activated ? '' : model.downloaded ? 'ready' : model.notice;
        return {
            game, setting: '', channel: 'stable', installed: model.activated ? model.offered : model.active, bundled: model.active,
            phase, busy, canceled: model.canceled, latest: model.live || model.downloaded ? model.offered : '',
            missing: model.downloaded ? 0 : model.size, done: busy ? model.size / 2 : 0, total: busy ? model.size : 0, speed: 0,
            error: model.downloadError, checkedAt: 0, needsLauncher: model.live && model.minLauncher ? model.minLauncher : '',
            update: { kind, version: kind ? model.offered : '', size: model.size, minLauncher: kind === 'needsLauncher' ? model.minLauncher : '',
                due: model.due, checkedAt: 1, playAfter: model.playAfter ?? Number.MAX_SAFE_INTEGER, declined: model.declined || '' }
        };
    };
    return model;
}

function open({ games = [show23], channels = {}, settings = {}, status = {}, replies = {}, choices = [], launcher } = {}) {
    const requests = [];
    const models = Object.fromEntries(games.map(game => [game.key, channels[game.key] || channelModel(game.key, { notice: '' })]));
    const runtime = { busy: false, success: true, error: '' };
    const backend = {
        'get-settings': { playerName: 'Player', language: 'en', offline: false, channel: 'stable', ...settings },
        'get-launcher-update': launcher || { enabled: false },
        'get-games': games,
        'get-play': { phase: 'idle' },
        'get-show24-play': { phase: 'idle' },
        'get-show26-play': { phase: 'idle' },
        'play-show23': true,
        'play-show24': true,
        'play-show26': true,
        'get-versus': idleVersus,
        'host-versus': { started: true },
        'join-versus': { started: true },
        'get-game-channel': ({ game }) => models[game]?.info() ?? {},
        'check-game-channel': ({ game, background, reason }) => {
            const model = models[game];
            model.checks.push(background ? 'background' : 'forced');
            if (background && !model.due) return false;
            model.due = false;
            if (reason === 'play') model.playAfter = view.clock.now + 30 * 60 * 1000;
            model.live = true;
            model.notice = model.minLauncher ? 'needsLauncher' : 'available';
            return true;
        },
        'download-game-channel': ({ game, version }) => {
            const model = models[game];
            if (!model.live || version !== model.offered) return false;
            model.downloading = 2;
            return true;
        },
        'cancel-game-channel': ({ game }) => {
            models[game].cancelRequested = true;
            return true;
        },
        'change-runtime': ({ operation, version }) => {
            const model = models.show23;
            if (operation === 'rollback') {
                model.rollingBack = model.brokenRuntime && model.undoable && version === model.active;
                return model.rollingBack;
            }
            return operation === 'update' && version === model.offered && model.downloaded;
        },
        'change-show24-runtime': ({ operation, version }) => operation === 'update' && version === models.show24.offered,
        'get-runtime-repair': () => {
            const model = models.show23;
            if (model.activationError) return { busy: false, success: false, error: model.activationError };
            if (model.rollingBack) {
                model.rollingBack = false;
                model.activated = false;
                model.rolledBack = true;
                model.notice = '';
                model.declined = model.offered;
                return runtime;
            }
            model.activated = true;
            return runtime;
        },
        'get-show24-runtime-repair': () => {
            models.show24.activated = true;
            return runtime;
        },
        'update-show26-package': ({ version }) => {
            models.show26.activated = version === models.show26.offered;
            return models.show26.activated;
        },
        ...replies
    };
    const statusOf = key => {
        const model = models[key];
        const failing = model.activated && model.brokenRuntime;
        return { ready: !failing, setUp: true, version: '1.00', folder: 'Q:\\Fixture\\' + key,
            runtimeUpdateVersion: model.downloaded && !model.activated && !model.rolledBack ? model.offered : '',
            ...(failing ? { runtimeError: 'The engine files do not match their manifest.',
                runtimeUndoVersion: model.undoable ? model.active : '' } : {}), ...(status[key] || {}) };
    };
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/mods-view.js', 'app/launcher-update.js',
            'app/match-data-view.js', 'app/versus-view.js', 'app/game-channel-view.js', 'app/main.js'],
        backend: { handle(command, payload) {
            requests.push({ command, payload });
            // A download runs for two status reads, then lands (or stops when cancelled).
            if (command === 'get-game-channel') {
                const model = models[payload.game];
                if (model?.downloading > 0 && --model.downloading === 0) {
                    if (model.cancelRequested) model.canceled = true;
                    else if (!model.downloadError) model.downloaded = true;
                }
            }
            if (command in backend) {
                const reply = backend[command];
                return typeof reply === 'function' ? reply(payload ?? {}, requests) : reply;
            }
            const game = games.find(item => item.commands.status === command);
            return game ? statusOf(game.key) : null;
        } }
    });
    const prompts = [];
    view.window.showMessageBox = async (title, body, buttons) => {
        const labels = buttons.map(button => typeof button === 'string' ? button : button.label);
        prompts.push({ title, body, labels: [...labels], focus: buttons.findIndex(button => button && button.focus) });
        const choice = choices.shift();
        return typeof choice === 'string' ? labels.indexOf(choice) : choice ?? labels.length - 1;
    };
    const id = name => view.document.getElementById(name);
    const sent = command => requests.filter(item => item.command === command);
    return { ...view, requests, models, prompts, choices, id, sent };
}

function order(view, commands) {
    return view.requests.map(item => item.command).filter(command => commands.includes(command));
}

test('game updates: sidebar labels use their own copy and Home keeps the full badge', async () => {
    const view = open({
        games: [show23, show24],
        channels: {
            show23: channelModel('show23'),
            show24: channelModel('show24', { notice: 'needsLauncher', offered: '0.1.7', minLauncher: '9.0.0' })
        }
    });
    await view.clock.advance(0);
    const line = key => view.id(key).querySelector('.nav-update-status');
    assert.equal(line('show23').hidden, false);
    assert.equal(line('show23').textContent, 'Update available');
    assert.equal(line('show23').getAttribute('title'), 'Update available · 0.2.10');
    assert.equal(view.id('game-update-badge').hidden, false);
    assert.equal(view.id('game-update-badge-text').textContent, 'Update available · 0.2.10');
    assert.equal(line('show24').textContent, 'Update launcher');
    assert.equal(line('show24').getAttribute('title'), 'Update launcher · 0.1.7');
    assert.equal(line('show24').classList.contains('is-launcher'), true);
    view.id('show24').click();
    await view.clock.advance(0);
    assert.equal(view.id('game-update-badge-text').textContent, 'Update the launcher first');
    assert.equal(view.id('game-update-badge').classList.contains('warn'), true);
});

test('game updates: a downloaded set is offered only when the runtime check can switch to it', async () => {
    const view = open({ channels: { show23: channelModel('show23', { notice: 'ready', downloaded: true }) } });
    await view.clock.advance(0);
    assert.equal(view.id('show23').querySelector('.nav-update-status').textContent, 'Update available');
    assert.equal(view.id('game-update-badge-text').textContent, 'Update available · 0.2.10');
    const blocked = open({
        channels: { show23: channelModel('show23', { notice: 'ready', downloaded: true }) },
        status: { show23: { runtimeUpdateVersion: '' } }
    });
    await blocked.clock.advance(0);
    assert.equal(blocked.id('game-update-badge').hidden, true);
    assert.equal(blocked.id('show23').querySelector('.nav-update-status').hidden, true);
});

test('game updates: Spanish uses Iniciador consistently and preserves the product name and version', async () => {
    const view = open({ settings: { language: 'es' } });
    await view.clock.advance(0);
    const { t } = view.window.LauncherI18n;
    for (const key of ['nav.launcher', 'settings.launcher', 'settings.launcherGroup']) {
        assert.equal(t(key), 'Iniciador', key);
    }
    assert.equal(t('nav.launcherVersion', { version: '1.2.3' }), 'Iniciador 1.2.3');
    assert.equal(t('app.title'), 'show-pc launcher');
    assert.equal(t('updateChannel.itemLauncher'), 'show-pc launcher');
    assert.equal(t('gameUpdate.reasonLauncher', { launcher: '1.2.3' }), 'necesita el iniciador 1.2.3 o posterior');
    assert.match(t('versus.error.protocol'), /^Los dos iniciadores /);
    for (const key of ['online.needsOnline', 'play.closingAfterSave', 'updateChannel.resultLauncherReady']) {
        assert.match(t(key), /\biniciador\b/, key);
    }
});

test('game updates: Spanish uses shorter sidebar copy for both update notices', async () => {
    const view = open({
        games: [show23, show24], settings: { language: 'es' },
        channels: {
            show23: channelModel('show23'),
            show24: channelModel('show24', { notice: 'needsLauncher', offered: '0.1.7', minLauncher: '9.0.0' })
        }
    });
    await view.clock.advance(0);
    assert.equal(view.id('show23').querySelector('.nav-update-status').textContent, 'Hay actualización');
    assert.equal(view.id('game-update-badge-text').textContent, 'Actualización disponible · 0.2.10');
    assert.equal(view.id('show24').querySelector('.nav-update-status').textContent, 'Actualiza el iniciador');
    view.id('show24').click();
    await view.clock.advance(0);
    assert.equal(view.id('game-update-badge-text').textContent, 'Actualiza primero el iniciador');
});

test('game updates: no badge offline, while the game runs, before it can be played or when it is newest', async () => {
    for (const [label, options] of [
        ['offline', { settings: { offline: true } }],
        ['offline from the next start', { settings: { offlineSaved: true } }],
        ['running', { status: { show23: { runtimeInUse: true } }, replies: { 'get-play': { phase: 'playing' } } }],
        ['not playable', { status: { show23: { ready: false, runtimeUnavailable: true } } }],
        ['newest', { channels: { show23: channelModel('show23', { notice: '' }) } }]
    ]) {
        const view = open({ channels: { show23: channelModel('show23') }, ...options });
        await view.clock.advance(0);
        assert.equal(view.id('game-update-badge').hidden, true, label);
        assert.equal(view.id('show23').querySelector('.nav-update-status')?.hidden ?? true, true, label);
    }
});

test('game updates: the start-up check asks each set-up game in turn, only when due, and never offline', async () => {
    const games = [show23, show24];
    const channels = {
        show23: channelModel('show23', { notice: '', due: true }),
        show24: channelModel('show24', { notice: '', due: false })
    };
    const view = open({ games, channels, launcher: { enabled: true, state: 'up-to-date' },
        replies: { 'check-launcher-update': { enabled: true, state: 'up-to-date' } } });
    await view.clock.advance(5000);
    const checks = view.sent('check-game-channel').map(item => JSON.stringify(item.payload));
    assert.deepEqual(checks, [JSON.stringify({ game: 'show23', background: true })], 'only the game whose result is due');
    const sequence = order(view, ['check-launcher-update', 'check-game-channel']);
    assert.deepEqual(sequence, ['check-launcher-update', 'check-game-channel'], 'after the launcher check');
    assert.equal(view.sent('download-game-channel').length, 0, 'never downloads in the background');
    assert.equal(view.id('game-update-badge-text').textContent, 'Update available · 0.2.10');

    const offline = open({ games, settings: { offline: true },
        channels: { show23: channelModel('show23', { due: true }), show24: channelModel('show24', { due: true }) } });
    await offline.clock.advance(5000);
    assert.equal(offline.sent('check-game-channel').length, 0);
    const notReady = open({ games, status: { show24: { ready: false, setUp: false } },
        channels: { show23: channelModel('show23', { due: true }), show24: channelModel('show24', { due: true }) } });
    await notReady.clock.advance(5000);
    assert.deepEqual(notReady.sent('check-game-channel').map(item => item.payload.game), ['show23']);
});

test('game updates: the start-up check waits for the clean-up that reading the status starts, but not for ever', async () => {
    const started = cleaning => {
        const model = channelModel('show26', { notice: '', due: true });
        let reads = 0;
        const asked = [];
        const blocked = () => reads <= cleaning;
        const view = open({ games: [show26], channels: { show26: model }, launcher: { enabled: true, state: 'up-to-date' },
            replies: {
                'check-launcher-update': { enabled: true, state: 'up-to-date' },
                'get-game-channel': () => { ++reads; return { ...model.info(), blocked: blocked() }; },
                'check-game-channel': () => {
                    asked.push(blocked());
                    if (blocked()) return false;
                    Object.assign(model, { due: false, live: true, notice: 'available' });
                    return true;
                }
            } });
        return { view, asked };
    };
    const short = started(6);
    await short.view.clock.advance(10000);
    assert.equal(short.asked.at(-1), false);
    assert.ok(short.asked.filter(Boolean).length, 'the first question came while the clean-up ran');
    assert.equal(short.view.id('game-update-badge-text').textContent, 'Update available · 0.2.10');

    const long = started(Infinity);
    await long.view.clock.advance(120000);
    assert.equal(long.asked.length, 51);
    assert.equal(long.view.id('game-update-badge').hidden, true);
});

test('game updates: switching installs refreshes the channel and parts before Play even during the check gap', async () => {
    for (const game of [show23, show24]) {
        const model = channelModel(game.key);
        const folder = 'Q:\\Old', localFolder = 'R:\\Copy';
        let switched = false, finish;
        const view = open({ games: [game], channels: { [game.key]: model }, replies: {
            [game.commands.status]: () => switched ? { ready: true, setUp: true, folder: localFolder } :
                { ready: true, setUp: true, folder, movedFolder: folder, localFolder },
            'get-parts': () => ({ parts: [{ part: 'emulator', version: model.active }] }),
            'choose-install': () => {
                switched = true;
                model.active = '0.2.10';
                model.offered = '0.2.11';
                return 'ok';
            },
            'get-game-channel': () => switched ? new Promise(resolve => { finish = () => resolve(model.info()); }) : model.info()
        } });
        await view.clock.advance(0);
        assert.equal(view.id('scorebug-runtime').textContent, '0.2.9');
        view.id('use-install').click();
        await view.clock.advance(0);
        assert.equal(view.id('play').disabled, true);
        assert.equal(view.id('game-update-badge').hidden, true);
        assert.equal(view.id('scorebug-runtime').textContent, '—');
        finish();
        await view.clock.advance(0);
        assert.equal(view.id('play').disabled, false);
        assert.equal(view.id('scorebug-runtime').textContent, '0.2.10');
        view.id('play').click();
        await view.clock.advance(1000);
        assert.equal(view.prompts[0].labels[1], 'Play 0.2.10');
        assert.match(view.prompts[0].body, /0\.2\.10\. 0\.2\.11 is available/);
    }
});

test('game updates: equal versions never show an offer on the tile or on Play', async () => {
    for (const game of [show23, show24, show26]) {
        for (const notice of ['available', 'needsLauncher', 'ready']) {
            const model = channelModel(game.key, { notice, downloaded: notice === 'ready', offered: '0.2.9' });
            const view = open({ games: [game], channels: { [game.key]: model },
                status: { [game.key]: { runtimeVersion: model.active } } });
            await view.clock.advance(0);
            assert.equal(view.id('game-update-badge').hidden, true);
            assert.equal(view.id(game.key).querySelector('.nav-update-status').hidden, true);
            view.id('play').click();
            await view.clock.advance(1000);
            assert.equal(view.prompts.length, 0);
            assert.equal(view.sent(game.commands.play).length, 1);
        }
    }
});

test('game updates: each game offers the version on its page', async () => {
    for (const key of ['show20', 'show21', 'show22', 'show23', 'show24', 'show24intl', 'show26']) {
        const base = key === 'show23' ? show23 : key === 'show26' ? show26 : show24;
        const game = { ...base, key, commands: { ...base.commands, status: 'get-' + key },
            displayName: key === 'show24intl' ? 'MLB The Show 24 International Classic' : 'MLB The Show ' + key.slice(4) };
        const model = channelModel(key, { active: '0.2.7' });
        const installed = key === 'show23' ? '0.2.8' : key === 'show26' ? '0.2.6' : model.active;
        const view = open({ games: [game], channels: { [key]: model },
            status: { [key]: { runtimeVersion: '0.2.6' } },
            replies: { 'get-parts': { parts: [{ part: 'emulator', version: '0.2.8' }, { part: 'server', version: '0.2.8' }] } } });
        await view.clock.advance(0);
        assert.equal(view.id('scorebug-runtime').textContent, installed, key);
        view.id('play').click();
        await view.clock.advance(1000);
        assert.equal(view.prompts[0].labels[1], 'Play ' + installed, key);
        assert.ok(view.prompts[0].body.startsWith('You have ' + game.displayName + ' ' + installed + '. 0.2.10 '), key);
    }
});

test('game updates: an unknown installed version keeps the original question and button', async () => {
    const view = open({ channels: { show23: channelModel('show23', { active: '' }) }, choices: ['Play this version'] });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(1000);
    assert.equal(view.prompts[0].body, 'MLB The Show 23 0.2.10 is available (about 3.0 MB). Update now, or play the version you have.');
    assert.equal(view.prompts[0].labels[1], 'Play this version');
    assert.equal(view.sent('play-show23').length, 1);
});

test('game updates: playing the installed version keeps the badge; Cancel and Esc do nothing', async () => {
    const view = open({ channels: { show23: channelModel('show23') }, choices: ['Play 0.2.9'] });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(1000);
    assert.equal(view.prompts.length, 1);
    const [prompt] = view.prompts;
    assert.equal(prompt.title, 'Update available');
    assert.equal(prompt.body, 'You have MLB The Show 23 0.2.9. 0.2.10 is available (about 3.0 MB).');
    assert.equal(JSON.stringify(prompt.labels), JSON.stringify(['Update and play', 'Play 0.2.9', 'Cancel']));
    assert.equal(view.sent('play-show23').length, 1);
    assert.equal(view.sent('download-game-channel').length + view.sent('change-runtime').length, 0);
    assert.equal(view.id('game-update-badge').hidden, false);

    const cancel = open({ channels: { show23: channelModel('show23') }, choices: ['Cancel'] });
    await cancel.clock.advance(0);
    cancel.id('play').click();
    await cancel.clock.advance(1000);
    assert.equal(cancel.sent('play-show23').length + cancel.sent('download-game-channel').length, 0);
    assert.equal(cancel.id('play').disabled, false);
    assert.equal(cancel.id('game-update-bar').hidden, true);
});

test('game updates: Update and play checks, downloads, switches, checks the runtime, then plays', async () => {
    const view = open({ channels: { show23: channelModel('show23') }, choices: ['Update and play'] });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(0);
    await view.clock.until(() => view.sent('download-game-channel').length, 5000, 'the download');
    assert.equal(view.id('game-update-bar').hidden, false);
    await view.clock.until(() => view.sent('play-show23').length, 20000, 'Play');
    assert.deepEqual(order(view, ['check-game-channel', 'download-game-channel', 'change-runtime', 'play-show23']),
        ['check-game-channel', 'download-game-channel', 'change-runtime', 'play-show23']);
    assert.equal(JSON.stringify(view.sent('check-game-channel').at(-1).payload), JSON.stringify({ game: 'show23' }));
    assert.equal(JSON.stringify(view.sent('change-runtime').at(-1).payload), JSON.stringify({ operation: 'update', version: '0.2.10' }));
    assert.equal(view.prompts.length, 1, 'the click is the confirmation: no Settings question');
    // The runtime check ran after the switch and before Play.
    const lastStatus = view.requests.map(item => item.command).lastIndexOf('get-show23', view.requests.findIndex(item => item.command === 'play-show23'));
    assert.ok(lastStatus > view.requests.findIndex(item => item.command === 'get-runtime-repair'));
    await view.clock.advance(1000);
    assert.equal(view.id('game-update-bar').hidden, true);
    assert.equal(view.id('game-update-badge').hidden, true);
});

for (const operation of ['update', 'rollback']) {
    test(`game updates: the availability poll pauses during ${operation}`, async () => {
        const updating = operation === 'update';
        let busy = true;
        const view = open({
            channels: { show23: channelModel('show23', { notice: 'ready', downloaded: true }) },
            status: { show23: { runtimeRollbackVersion: '0.2.8' } },
            choices: updating ? ['Update and play', 'Cancel'] : [1],
            replies: { 'change-runtime': true, 'get-runtime-repair': () => ({ busy, success: false, error: 'in-use' }) }
        });
        await view.clock.advance(0);
        const statusReads = () => view.sent('get-show23').length;
        const initial = statusReads();
        await view.clock.advance(1000);
        assert.ok(statusReads() > initial, 'the availability poll is active');

        if (!updating) view.id('game-settings-open').click();
        view.id(updating ? 'play' : 'settings-rollback-runtime-show23').click();
        await view.clock.until(() => view.sent('get-runtime-repair').length, 1000, 'the runtime change');
        assert.equal(view.sent('change-runtime')[0].payload.operation, operation);
        const duringChange = statusReads();
        await view.clock.advance(2000);
        assert.equal(statusReads(), duringChange, 'the availability poll does not probe during the runtime change');

        busy = false;
        await view.clock.advance(1500);
        assert.ok(statusReads() > duringChange, 'status is read again after the runtime change');
    });
}

test('game updates: progress shows percent and the steps, and a downloaded set skips the download', async () => {
    const view = open({ channels: { show23: channelModel('show23', { live: true }) }, choices: ['Update and play'] });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.until(() => view.sent('download-game-channel').length, 5000, 'the download');
    await view.clock.until(() => /Downloading MLB The Show 23 0\.2\.10… 50%/.test(view.id('game-update-text').textContent), 5000, 'progress');
    assert.equal(view.id('game-update-progress').hidden, false);
    assert.equal(view.id('game-update-cancel').hidden, false);
    assert.equal(view.sent('check-game-channel').length, 0, 'the offer of this session is used');
    await view.clock.until(() => view.sent('play-show23').length, 20000, 'Play');

    const ready = open({ channels: { show23: channelModel('show23', { notice: 'ready', downloaded: true }) }, choices: ['Update and play'] });
    await ready.clock.advance(0);
    ready.id('play').click();
    await ready.clock.until(() => ready.sent('play-show23').length, 20000, 'Play');
    assert.equal(ready.prompts[0].body, 'You have MLB The Show 23 0.2.9. 0.2.10 is downloaded, but not installed yet.');
    assert.equal(ready.sent('download-game-channel').length, 0);
    assert.equal(ready.sent('change-runtime').length, 1);
});

test('game updates: Cancel during the download activates nothing and keeps Play and the badge', async () => {
    const view = open({ channels: { show23: channelModel('show23', { live: true }) }, choices: ['Update and play'] });
    view.models.show23.downloading = 0;
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.until(() => !view.id('game-update-cancel').hidden, 5000, 'Cancel');
    view.id('game-update-cancel').click();
    await view.clock.advance(5000);
    assert.equal(view.sent('cancel-game-channel').length, 1);
    assert.equal(view.sent('change-runtime').length + view.sent('play-show23').length, 0);
    assert.equal(view.id('game-update-text').textContent, 'Update cancelled. Your current version is still installed.');
    assert.equal(view.id('game-update-dismiss').hidden, false);
    assert.equal(view.id('play').disabled, false);
    assert.equal(view.id('game-update-badge').hidden, false);
    view.id('game-update-dismiss').click();
    assert.equal(view.id('game-update-bar').hidden, true);
});

test('game updates: a failed download or switch says why and offers Play this version and Try again', async () => {
    const failed = open({ channels: { show23: channelModel('show23', { live: true, downloadError: 'Could not download show23-emulator-0.2.10.zip.' }) },
        choices: ['Update and play', 'Play 0.2.9'] });
    await failed.clock.advance(0);
    failed.id('play').click();
    await failed.clock.until(() => failed.sent('play-show23').length, 20000, 'Play 0.2.9');
    assert.equal(failed.prompts[1].body,
        'The update didn\'t finish: Could not download show23-emulator-0.2.10.zip. Your current version is still installed.');
    assert.equal(JSON.stringify(failed.prompts[1].labels), JSON.stringify(['Play 0.2.9', 'Try again', 'Cancel']));
    assert.equal(failed.sent('change-runtime').length, 0);

    const switchFails = open({ channels: { show23: channelModel('show23', { live: true, activationError: 'The runtime could not be staged.' }) },
        choices: ['Update and play', 'Try again', 'Cancel'] });
    await switchFails.clock.advance(0);
    switchFails.id('play').click();
    await switchFails.clock.until(() => switchFails.prompts.length === 3, 30000, 'the second failure');
    await switchFails.clock.advance(1000);
    assert.match(switchFails.prompts[1].body, /^The update didn't finish: The runtime could not be staged\. Your current version/);
    assert.equal(switchFails.prompts[2].labels[0], 'Play 0.2.9');
    assert.equal(switchFails.sent('change-runtime').length, 2, 'Try again switches again');
    assert.equal(switchFails.sent('play-show23').length, 0, 'Play does not start after a failed switch');
    assert.equal(switchFails.id('play').disabled, false);
    assert.equal(switchFails.id('game-update-bar').hidden, true);
});

test('game updates: a set for a newer launcher offers Update launcher or Play this version', async () => {
    const choices = ['Update launcher'];
    const view = open({
        channels: { show23: channelModel('show23', { notice: 'needsLauncher', minLauncher: '9.0.0' }) },
        launcher: { enabled: true, state: 'available', latest: '9.0.0', current: '1.6.4', canInstall: true, size: 1048576 },
        replies: { 'check-launcher-update': { enabled: true, state: 'available', latest: '9.0.0', current: '1.6.4', canInstall: true } },
        choices
    });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(1000);
    assert.equal(view.prompts[0].body,
        'You have MLB The Show 23 0.2.9. 0.2.10 needs launcher 9.0.0 or newer, so update the launcher first.');
    assert.equal(JSON.stringify(view.prompts[0].labels), JSON.stringify(['Update launcher', 'Play 0.2.9', 'Cancel']));
    assert.equal(view.prompts[1].title, 'Update the launcher', 'the existing launcher update asks next');
    assert.equal(view.sent('play-show23').length + view.sent('download-game-channel').length, 0);

    view.choices.push('Play 0.2.9');
    view.id('play').click();
    await view.clock.advance(1000);
    assert.equal(view.sent('play-show23').length, 1);
});

test('game updates: no prompt during Verify, a card download or when nothing is newer', async () => {
    for (const [label, options] of [
        ['card download', { replies: { 'get-card-import': { supported: true, busy: true, total: 4, page: 1 } } }],
        ['verify', { replies: { 'verify-show23': true, 'get-verify': { busy: true } }, verify: true }],
        ['newest', { channels: { show23: channelModel('show23', { notice: '' }) } }]
    ]) {
        const view = open({ channels: { show23: channelModel('show23') }, choices: ['Update and play'], ...options });
        await view.clock.advance(0);
        if (options.verify) {
            view.id('verify').click();
            await view.clock.advance(0);
        }
        view.id('play').click();
        await view.clock.advance(1000);
        assert.equal(view.prompts.length, 0, label);
        assert.equal(view.sent('play-show23').length, 1, label);
        assert.equal(view.sent('download-game-channel').length, 0, label);
    }
});

test('game updates: Friend Match Host and Join ask first; Cancel hosts nothing', async () => {
    const view = open({ channels: { show23: channelModel('show23') }, choices: ['Cancel', 'Play 0.2.9'] });
    await view.clock.advance(0);
    view.id('versus-open').click();
    await view.clock.advance(0);
    view.id('versus-port').value = '3450';
    view.id('versus-host').click();
    await view.clock.advance(1000);
    assert.equal(view.prompts.length, 1);
    assert.equal(view.sent('host-versus').length, 0);
    view.id('versus-target').value = 'ABCD-EFGH';
    view.id('versus-join').click();
    await view.clock.advance(1000);
    assert.equal(view.prompts.length, 2);
    assert.equal(view.sent('join-versus').length, 1);
    for (const prompt of view.prompts) {
        assert.equal(prompt.body, 'You have MLB The Show 23 0.2.9. 0.2.10 is available (about 3.0 MB).');
        assert.deepEqual(prompt.labels, ['Update and play', 'Play 0.2.9', 'Cancel']);
    }
});

test('game updates: Show 26 keeps the trial visible alongside a newer download and Update', async () => {
    const trialVersion = '0.1.15-beta.3';
    const model = channelModel('show26', { active: '0.1.15-beta.2', offered: '0.1.15-beta.7', live: true });
    const view = open({ games: [show26], channels: { show26: model }, replies: {
        'get-game-channel': () => ({ ...model.info(), multipart: true, hasRun: true, trialVersion,
            requiresOnline: true, restore: model.active, phase: model.notice ? model.info().phase : 'pending' })
    } });
    await view.clock.advance(0);
    const badge = view.id('show26').querySelector('.nav-update-status');
    const confirmation = view.id('show26-confirmation');
    const download = () => view.id('game-channel-download-show26');
    assert.equal(badge.hidden, false);
    assert.equal(badge.getAttribute('title'), 'Update available · ' + model.offered);
    assert.ok(view.id('game-channel-status-show26').textContent.includes(model.offered));
    assert.equal(download().hidden, false);
    assert.equal(download().disabled, false);
    assert.equal(download().textContent, 'Download ' + model.offered);
    assert.equal(confirmation.hidden, false);
    assert.ok(confirmation.textContent.startsWith(trialVersion + ' is ready to try.'));
    assert.match(confirmation.textContent, /local Diamond Dynasty server/);
    download().click();
    await view.clock.until(() => view.id('settings-update-show26'), 5000, 'Update');
    assert.equal(view.sent('download-game-channel')[0].payload.version, model.offered);
    assert.ok(view.id('game-channel-status-show26').textContent.includes(model.offered));
    assert.ok(confirmation.textContent.includes(trialVersion));
    model.downloaded = false;
    model.offered = trialVersion;
    model.notice = '';
    await view.window.GameChannelView.reread();
    assert.equal(badge.hidden, true);
    assert.equal(download().hidden, true);
    assert.equal(view.id('game-channel-status-show26').hidden, true);
    assert.equal(confirmation.hidden, false);
    assert.ok(confirmation.textContent.includes(trialVersion));
});

test('game updates: Show 26 refreshes a saved offer before downloading over a trial', async () => {
    const model = channelModel('show26', { active: '0.1.15-beta.2', offered: '0.1.15-beta.7' });
    const view = open({ games: [show26], channels: { show26: model }, status: { show26: { runtimeVersion: '0.1.10' } }, choices: ['Update and play'], replies: {
        'get-game-channel': () => model.live ? model.info() :
            { ...model.info(), phase: 'pending', trialVersion: '0.1.15-beta.3', latest: '0.1.15-beta.3' }
    } });
    await view.clock.advance(0);
    assert.equal(view.id('game-channel-download-show26').hidden, true);
    view.id('play').click();
    await view.clock.until(() => view.sent('play-show26').length, 20000, 'Play');
    const commands = ['check-game-channel', 'download-game-channel', 'update-show26-package', 'play-show26'];
    assert.deepEqual(order(view, commands), commands);
});

test('game updates: Show 26 names the large download and switches with its own command', async () => {
    const model = channelModel('show26', { offered: '0.1.11', size: 1.8 * 1024 ** 3, live: true });
    const view = open({ games: [show26], channels: { show26: model }, status: { show26: { runtimeVersion: '0.1.10' } }, choices: ['Update and play'] });
    await view.clock.advance(0);
    assert.equal(view.id('game-update-badge-text').textContent, 'Update available · 0.1.11');
    view.id('play').click();
    await view.clock.until(() => view.sent('play-show26').length, 20000, 'Play');
    assert.equal(view.prompts[0].body, 'You have MLB The Show 26 0.1.10. 0.1.11 is available (about 1.8 GB). ' +
        'This is a large download.');
    assert.deepEqual(order(view, ['download-game-channel', 'update-show26-package', 'play-show26']),
        ['download-game-channel', 'update-show26-package', 'play-show26']);
    assert.equal(JSON.stringify(view.sent('update-show26-package')[0].payload), JSON.stringify({ version: '0.1.11' }));
});

test('game updates: every string exists in all four languages', async () => {
    const view = open();
    await view.clock.advance(0);
    const i18n = view.window.LauncherI18n;
    const keys = ['badge', 'badgeLauncher', 'title', 'body', 'bodyReady', 'bodyLauncher', 'size', 'large', 'updateAndPlay',
        'bodyInstalled', 'bodyReadyInstalled', 'bodyLauncherInstalled', 'playThisInstalled',
        'playThis', 'updateLauncher', 'tryAgain', 'checking', 'downloading', 'installing', 'starting', 'failed', 'cancelled',
        'reasonApply', 'reasonLauncher', 'reasonBusy', 'reasonInUse', 'reasonUnknown'];
    const english = {};
    for (const language of ['en', 'fr', 'es', 'ru']) {
        i18n.setLanguage(language);
        for (const key of keys) {
            const text = i18n.t('gameUpdate.' + key, { game: 'G', version: 'V', installed: 'I', new: 'N', size: 'S', launcher: 'L', percent: 5, reason: 'R' });
            assert.notEqual(text, 'gameUpdate.' + key, `${language} ${key}`);
            assert.doesNotMatch(text, /\{\{/, `${language} ${key}`);
            if (language === 'en') english[key] = text;
            else if (!['tryAgain'].includes(key)) assert.notEqual(text, english[key], `${language} ${key} is translated`);
        }
        for (const [key, values] of [['body', ['G', 'V', 'S']], ['bodyLauncher', ['G', 'V', 'L']], ['failed', ['R']],
            ['bodyInstalled', ['G', 'I', 'N', 'S']], ['bodyReadyInstalled', ['G', 'I', 'N']],
            ['bodyLauncherInstalled', ['G', 'I', 'N', 'L']], ['playThisInstalled', ['I']]]) {
            const text = i18n.t('gameUpdate.' + key, { game: 'G', version: 'V', installed: 'I', new: 'N', size: 'S', launcher: 'L', reason: 'R' });
            for (const value of values) assert.ok(text.includes(value), `${language} ${key} keeps ${value}`);
        }
    }
});

test('game updates: after Restore previous the restored-from version is not offered, and a newer one starts on Play this version', async () => {
    // The backend leaves out a declined version (update_notice::classify); the page shows nothing for it.
    const restored = open({ channels: { show23: channelModel('show23', { notice: '', declined: '0.2.10' }) }, choices: ['Update and play'] });
    await restored.clock.advance(0);
    assert.equal(restored.id('game-update-badge').hidden, true);
    restored.id('play').click();
    await restored.clock.advance(1000);
    assert.equal(restored.prompts.length, 0);
    assert.equal(restored.sent('play-show23').length, 1);

    const newer = open({ channels: { show23: channelModel('show23', { offered: '0.2.11', declined: '0.2.10' }) },
        choices: ['Cancel'] });
    await newer.clock.advance(0);
    newer.id('play').click();
    await newer.clock.advance(1000);
    assert.equal(newer.prompts.length, 1);
    assert.equal(newer.prompts[0].labels[newer.prompts[0].focus], 'Play 0.2.9');
    // Without a Restore, nothing is focused by the prompt (the dialog's own default).
    const plain = open({ channels: { show23: channelModel('show23') }, choices: ['Cancel'] });
    await plain.clock.advance(0);
    plain.id('play').click();
    await plain.clock.advance(1000);
    assert.equal(plain.prompts[0].focus, -1);
});

test('game updates: the dialog puts the default focus on the button it is asked to', async () => {
    const view = page({ scripts: ['core/i18n.js', 'ui/message-box.js'], backend: { handle: () => null } });
    view.window.showMessageBox('Update available', 'Body', ['Update and play', { label: 'Play this version', secondary: true, focus: true },
        { label: 'Cancel', cancel: true }]);
    await view.clock.advance(0);
    const buttons = view.document.querySelectorAll('#message-box .mb-buttons button');
    assert.deepEqual(buttons.map(button => button.hasAttribute('data-autofocus')), [false, true, false]);
    assert.equal(buttons[1].className, 'btn btn-secondary');
});

test('game updates: Update launcher from the prompt leaves Restart now usable once the prompt closes', async () => {
    let launcherState = { enabled: true, state: 'available', latest: '9.0.0', current: '1.6.4', canInstall: true, size: 1048576 };
    const view = open({
        channels: { show23: channelModel('show23', { notice: 'needsLauncher', minLauncher: '9.0.0' }) },
        launcher: () => launcherState,
        replies: {
            'check-launcher-update': () => launcherState,
            'start-launcher-update': () => {
                launcherState = { ...launcherState, state: 'ready', readyVersion: '9.0.0' };
                return true;
            }
        },
        choices: ['Update launcher', 'Update']
    });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.until(() => view.sent('start-launcher-update').length, 10000, 'the launcher update');
    await view.clock.advance(3000);
    assert.equal(view.id('launcher-update-bar').hidden, false);
    assert.equal(view.id('launcher-update-action').textContent, 'Restart now');
    assert.equal(view.id('launcher-update-action').disabled, false);
});

test('game updates: Show 26 applies a downloaded set even when its last check failed', async () => {
    const model = channelModel('show26', { offered: '0.1.11', notice: 'ready' });
    const errored = () => ({ ...model.info(), phase: model.activated ? 'pending' : 'error', error: model.activated ? '' :
        'Could not download set.json.', multipart: true, hasRun: true, installed: model.activated ? '0.1.11' : '0.1.10',
        bundled: '0.1.11', latest: model.activated ? '0.1.11' : '0.1.10' });
    const view = open({ games: [show26], channels: { show26: model }, status: { show26: { runtimeVersion: '0.1.10' } }, choices: ['Update and play'],
        replies: { 'get-game-channel': errored } });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.until(() => view.sent('play-show26').length, 20000, 'Play');
    assert.equal(view.prompts[0].body, 'You have MLB The Show 26 0.1.10. 0.1.11 is downloaded, but not installed yet.');
    assert.equal(JSON.stringify(view.sent('update-show26-package')[0].payload), JSON.stringify({ version: '0.1.11' }));
    assert.equal(view.sent('download-game-channel').length, 0);
});

test('game updates: a new runtime that fails its check is undone and the previous version plays', async () => {
    const view = open({ channels: { show23: channelModel('show23', { live: true, brokenRuntime: true, undoable: true }) },
        choices: ['Update and play', 'Play 0.2.9'] });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.until(() => view.sent('play-show23').length, 30000, 'Play 0.2.9');
    assert.deepEqual(view.sent('change-runtime').map(item => item.payload.operation), ['update', 'rollback']);
    assert.equal(view.sent('change-runtime')[1].payload.version, '0.2.9');
    assert.equal(view.prompts[1].body, 'MLB The Show 23 0.2.10 didn\'t pass its check (The engine files do not match their manifest), ' +
        'so the update was undone. 0.2.9 is back and ready to play.');
    assert.equal(view.prompts[1].labels[view.prompts[1].focus], 'Play 0.2.9');
    assert.equal(view.id('game-update-badge').hidden, true, 'the undone version is not offered again');

    const stuck = open({ channels: { show23: channelModel('show23', { live: true, brokenRuntime: true, undoable: false }) },
        choices: ['Update and play'] });
    await stuck.clock.advance(0);
    stuck.id('play').click();
    await stuck.clock.until(() => stuck.prompts.length === 2, 30000, 'the message');
    await stuck.clock.advance(1000);
    assert.match(stuck.prompts[1].body, /^MLB The Show 23 0\.2\.10 is installed but didn't pass its check: The engine files do not match/);
    assert.match(stuck.prompts[1].body, /the game’s Settings > Updates and choose Restore previous\.$/);
    assert.equal(stuck.sent('play-show23').length, 0, 'never plays a runtime that failed its check');
    assert.equal(stuck.sent('change-runtime').length, 1);
});

test('game updates: Play, Host and Join share the thirty-minute gap, and never check offline', async () => {
    const view = open({ channels: { show23: channelModel('show23', { notice: '', playAfter: 0 }) },
        choices: ['Cancel', 'Cancel', 'Cancel', 'Cancel', 'Cancel'] });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(0);
    assert.equal(view.sent('check-game-channel').length, 1, 'Play checks when the result is old');
    assert.equal(view.prompts[0].title, 'Update available');
    assert.deepEqual(view.prompts[0].labels, ['Update and play', 'Play 0.2.9', 'Cancel']);
    assert.equal(view.id('game-update-badge-text').textContent, 'Update available · 0.2.10');
    view.id('play').click();
    await view.clock.advance(0);
    assert.equal(view.sent('check-game-channel').length, 1, 'Play reuses the fresh result');
    view.id('versus-open').click();
    await view.clock.advance(0);
    view.id('versus-port').value = '3450';
    view.id('versus-host').click();
    await view.clock.advance(2000);
    assert.deepEqual(view.models.show23.checks, ['forced']);
    assert.equal(view.prompts.length, 3, 'Host offers the version found at Play');
    assert.equal(view.sent('host-versus').length, 0);
    view.id('versus-target').value = 'ABCD-EFGH';
    view.id('versus-join').click();
    await view.clock.advance(2000);
    assert.deepEqual(view.models.show23.checks, ['forced'], 'within thirty minutes the last check stands');
    await view.clock.advance(25 * 60 * 1000);
    view.id('versus-join').click();
    await view.clock.advance(2000);
    assert.deepEqual(view.models.show23.checks, ['forced'], 'twenty-five minutes later the last check still stands');
    await view.clock.advance(5 * 60 * 1000);
    view.id('versus-join').click();
    await view.clock.advance(2000);
    assert.deepEqual(view.models.show23.checks, ['forced', 'forced']);

    const failing = open({ channels: { show23: channelModel('show23', { notice: '', playAfter: 0 }) }, replies: { 'check-game-channel': () => false } });
    await failing.clock.advance(0);
    failing.id('versus-open').click();
    await failing.clock.advance(0);
    failing.id('versus-port').value = '3450';
    failing.id('versus-host').click();
    await failing.clock.advance(2000);
    assert.equal(failing.prompts.length, 0);
    assert.equal(failing.sent('host-versus').length, 1, 'a failed check lets the match go ahead');

    const offline = open({ settings: { offline: true }, channels: { show23: channelModel('show23', { notice: '', playAfter: 0 }) } });
    await offline.clock.advance(0);
    offline.id('versus-open').click();
    await offline.clock.advance(0);
    offline.id('versus-port').value = '3450';
    offline.id('versus-host').click();
    await offline.clock.advance(2000);
    assert.equal(offline.sent('check-game-channel').length, 0);
});

for (const outcome of ['failed', 'slow', 'rejected']) {
    test(`game updates: a ${outcome} check still offers a cached update at Play`, async () => {
        const model = channelModel('show26', { playAfter: 0 });
        let asked = false;
        const view = open({ games: [show26], channels: { show26: model }, choices: ['Play this version'], replies: {
            'check-game-channel': () => {
                asked = true;
                if (outcome === 'rejected') return Promise.reject(new Error('check unavailable'));
                return true;
            },
            'get-game-channel': () => ({
                ...model.info(), phase: asked && outcome === 'slow' ? 'checking' : 'idle',
                busy: asked && outcome === 'slow', checkFailed: asked && outcome === 'failed'
            })
        } });
        await view.clock.advance(0);
        view.id('play').click();
        if (outcome === 'slow') {
            await view.clock.advance(4999);
            assert.equal(view.prompts.length, 0);
            assert.equal(view.sent('play-show26').length, 0);
            await view.clock.advance(1);
        } else {
            await view.clock.advance(0);
        }
        assert.equal(asked, true);
        assert.equal(view.prompts.length, 1);
        assert.match(view.prompts[0].body, /0\.2\.10/);
        assert.deepEqual(view.prompts[0].labels, ['Update and play', 'Play this version', 'Cancel']);
        assert.equal(view.sent('play-show26').length, 1);
    });
}

test('game updates: a failed check with no cached update lets Play proceed immediately', async () => {
    const model = channelModel('show26', { notice: '', playAfter: 0 });
    let asked = false;
    const view = open({ games: [show26], channels: { show26: model }, replies: {
        'check-game-channel': () => { asked = true; return true; },
        'get-game-channel': () => ({ ...model.info(), checkFailed: asked })
    } });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(0);
    assert.equal(asked, true);
    assert.equal(view.prompts.length, 0);
    assert.equal(view.sent('play-show26').length, 1);
});

test('game updates: Play this version starts while Home is refreshing the rosters', async () => {
    const model = channelModel('show23', { playAfter: 0 });
    let checked = false;
    let finishRosterCheck;
    const rosterCheck = new Promise(resolve => { finishRosterCheck = resolve; });
    const view = open({ channels: { show23: model }, choices: ['Play 0.2.9'], replies: {
        'get-mods': () => rosterCheck,
        'check-game-channel': () => { checked = true; return true; },
        'get-game-channel': () => ({ ...model.info(), checkFailed: checked })
    } });
    await view.clock.advance(0);
    assert.ok(view.sent('get-mods').length);
    view.id('play').click();
    await view.clock.advance(0);
    assert.equal(checked, true);
    assert.equal(view.prompts[0].title, 'Update available');
    assert.equal(view.sent('play-show23').length, 1);
    finishRosterCheck(null);
    await view.clock.advance(0);
});

test('game updates: the Home check reports progress and results and is disabled offline or playing', async () => {
    const model = channelModel('show23', { notice: '' });
    let checking = false, finished = false;
    const view = open({ channels: { show23: model }, replies: {
        'check-game-channel': () => { checking = true; return true; },
        'get-game-channel': () => ({ ...model.info(), busy: checking && !finished })
    } });
    await view.clock.advance(0);
    const button = view.id('game-update-check');
    assert.equal(button.textContent, 'Check for updates');
    assert.equal(button.disabled, false);
    button.click();
    await view.clock.advance(0);
    assert.equal(button.disabled, true);
    assert.equal(button.textContent, 'Checking…');
    finished = true;
    await view.clock.advance(500);
    assert.equal(button.disabled, false);
    assert.equal(view.id('game-update-status').textContent, 'Up to date');
    model.notice = 'available';
    button.click();
    await view.clock.advance(500);
    assert.equal(view.id('game-update-status').textContent, '');
    assert.equal(view.id('game-update-badge-text').textContent, 'Update available · 0.2.10');
    assert.equal(view.id('show23').querySelector('.nav-update-status').textContent, 'Update available');
    const offline = open({ settings: { offline: true } });
    const playing = open({ replies: { 'get-play': { phase: 'playing' } } });
    await offline.clock.advance(0);
    assert.equal(offline.id('game-update-check').disabled, true);
    await playing.clock.advance(0);
    playing.id('play').click();
    await playing.clock.advance(0);
    assert.equal(playing.id('stop-play').hidden, false);
    assert.equal(playing.id('game-update-check').disabled, true);
});

// Right after the launcher opens it can be busy for a moment, and the first answer about updates can still be on its way.
// Play then waits for its check instead of starting the old version without a question.
test('game updates: Play asks although the first check is refused while the launcher is busy', async () => {
    const model = channelModel('show26', { notice: '', playAfter: 0 });
    let refused = 0;
    const view = open({ games: [show26], channels: { show26: model }, choices: ['Play this version'], replies: {
        'get-game-channel': () => ({ ...model.info(), blocked: refused < 3 }),
        'check-game-channel': ({ reason }) => {
            if (reason !== 'play' || ++refused < 3) return false;
            model.live = true;
            model.notice = 'available';
            return true;
        } } });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(400);
    assert.equal(view.sent('play-show26').length, 0, 'Play waits for the answer');
    await view.clock.until(() => view.sent('play-show26').length, 5000, 'Play');
    assert.equal(refused, 3);
    assert.equal(view.prompts.length, 1);
});

// Show 26's first status after opening starts a short clean-up: busy, blocked, and no word about an update it knows.
for (const [name, playAfter] of [['asks the feed', 0], ['offers the update it already knows', Number.MAX_SAFE_INTEGER]]) {
    test('game updates: Play waits for the clean-up after opening, then ' + name, async () => {
        const model = channelModel('show26', { notice: playAfter ? 'available' : '', playAfter });
        let cleaning = true;
        const view = open({ games: [show26], channels: { show26: model }, choices: ['Play this version'], replies: {
            'get-game-channel': () => {
                const info = model.info();
                return cleaning ? { ...info, busy: true, blocked: true, phase: 'cleaning', update: { ...info.update, kind: '', version: '' } } :
                    { ...info, blocked: false };
            },
            'check-game-channel': ({ reason }) => {
                if (cleaning || reason !== 'play' || playAfter) return false;
                model.live = true;
                model.notice = 'available';
                return true;
            } } });
        await view.clock.advance(0);
        view.id('play').click();
        await view.clock.advance(1200);
        assert.equal(view.sent('play-show26').length, 0, 'Play waits for the clean-up');
        cleaning = false;
        await view.clock.until(() => view.sent('play-show26').length, 5000, 'Play');
        assert.equal(view.prompts.length, 1);
    });
}

test('game updates: Play does not wait for ever on a busy launcher', async () => {
    const model = channelModel('show26', { notice: '', playAfter: 0 });
    const view = open({ games: [show26], channels: { show26: model }, replies: {
        'get-game-channel': () => ({ ...model.info(), blocked: true }), 'check-game-channel': false } });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.until(() => view.sent('play-show26').length, 6000, 'Play');
    const asked = view.sent('check-game-channel').length;
    await view.clock.advance(5000);
    assert.equal(view.sent('check-game-channel').length, asked, 'the retries end with the wait');
});

test('game updates: a feed that never answers holds Play up for five seconds at most, without an error', async () => {
    const model = channelModel('show26', { notice: '', playAfter: 0 });
    let asked = false;
    const view = open({ games: [show26], channels: { show26: model }, replies: {
        'get-game-channel': () => ({ ...model.info(), phase: asked ? 'checking' : 'idle', busy: asked, blocked: asked }),
        'check-game-channel': () => { asked = true; return true; } } });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(4500);
    assert.equal(view.sent('play-show26').length, 0);
    await view.clock.advance(600);
    assert.equal(view.sent('play-show26').length, 1);
    assert.equal(view.prompts.length, 0);
    assert.equal(view.window.document.querySelectorAll('.toast.error').length, 0);
});

test('game updates: offline, Play starts at once', async () => {
    const view = open({ games: [show26], channels: { show26: channelModel('show26', { notice: '', playAfter: 0 }) },
        settings: { offline: true } });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(0);
    assert.equal(view.sent('play-show26').length, 1);
    assert.equal(view.sent('check-game-channel').filter(item => item.payload.reason === 'play').length, 0);
});

test('game updates: while Play waits the page says so, and a second press starts nothing twice', async () => {
    const model = channelModel('show26', { notice: '', playAfter: 0 });
    let blocked = true;
    const view = open({ games: [show26], channels: { show26: model }, replies: {
        'get-game-channel': () => ({ ...model.info(), blocked }), 'check-game-channel': false } });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(1000);
    assert.equal(view.id('game-update-controls').hidden, false);
    assert.equal(view.id('game-update-check').textContent, 'Checking…');
    assert.equal(view.id('play').disabled, true);
    view.id('play').disabled = false; // a press that gets through all the same
    view.id('play').click();
    await view.clock.advance(1000);
    assert.equal(view.sent('play-show26').length, 0);
    blocked = false;
    await view.clock.until(() => view.sent('play-show26').length, 3000, 'Play');
    await view.clock.advance(6000);
    assert.equal(view.sent('play-show26').length, 1);
    assert.equal(view.id('game-update-check').textContent, 'Check for updates');
});

test('game updates: Play is not held up when everything is known', async () => {
    const model = channelModel('show26', { notice: '' }); // asked within the last thirty minutes
    const view = open({ games: [show26], channels: { show26: model } });
    await view.clock.advance(0);
    const before = view.requests.length;
    view.id('play').click();
    await view.clock.advance(0);
    assert.equal(view.sent('play-show26').length, 1);
    assert.equal(view.sent('check-game-channel').filter(item => item.payload.reason === 'play').length, 0);
    const commands = view.requests.map(item => item.command);
    assert.ok(!commands.slice(before, commands.indexOf('play-show26')).includes('get-game-channel'));
});

test('game updates: Play pressed before the page knows about updates still asks', async () => {
    const model = channelModel('show26', { notice: '', playAfter: 0 });
    let known;
    const ready = new Promise(resolve => { known = resolve; });
    const view = open({ games: [show26], channels: { show26: model }, choices: ['Play this version'], replies: {
        'get-game-channel': async () => { await ready; return model.info(); } } });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(0);
    assert.equal(view.sent('play-show26').length, 0);
    known();
    await view.clock.until(() => view.sent('play-show26').length, 5000, 'Play');
    assert.equal(view.prompts.length, 1);
});

test('game updates: Home check copy is translated in every supported language', async () => {
    const strings = {
        en: ['Check for updates', 'Checking…', 'Up to date', 'Couldn’t check for updates right now. Try again later.'],
        fr: ['Rechercher des mises à jour', 'Recherche…', 'À jour', 'Vérification indisponible. Réessayez plus tard.'],
        es: ['Buscar actualizaciones', 'Buscando…', 'Al día', 'No se pudo comprobar. Inténtalo más tarde.'],
        ru: ['Проверить обновления', 'Проверка…', 'Актуально', 'Не удалось проверить обновления. Попробуйте позже.']
    };
    for (const [language, expected] of Object.entries(strings)) {
        const view = open({ settings: { language } });
        await view.clock.advance(0);
        assert.equal(view.id('game-update-check').textContent, expected[0]);
        assert.deepEqual(['action', 'checking', 'current', 'unavailable'].map(key =>
            view.window.LauncherI18n.t('gameCheck.' + key)), expected);
    }
});

test('game updates: Verify Files and the card download wait while an update runs', async () => {
    const view = open({ channels: { show23: channelModel('show23', { live: true }) }, choices: ['Update and play'],
        replies: { 'get-card-import': { supported: true, busy: false } } });
    await view.clock.advance(0);
    assert.equal(view.id('verify').disabled, false);
    view.id('play').click();
    await view.clock.until(() => view.sent('download-game-channel').length, 5000, 'the download');
    await view.clock.advance(0);
    assert.equal(view.id('verify').disabled, true);
    assert.equal(view.id('import-cards').disabled, true);
    await view.clock.until(() => view.sent('play-show23').length, 20000, 'Play');
});
