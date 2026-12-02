const assert = require('node:assert/strict');
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const { page, test } = require('./harness');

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
const idle = { supported: true, capability: 1, checking: false, blocked: '', playPhase: 'idle', phase: 'idle', role: '',
    error: '', errorPart: '', protocol: 2, port: 3450, fingerprint: '', addresses: [], outcome: '', playResult: '' };

function open(versus, overrides = {}) {
    const requests = [];
    const backend = { versus: typeof versus === 'function' ? versus : () => versus };
    const replies = {
        'get-settings': { playerName: 'Host Player', language: 'en', offline: true, channel: 'stable' },
        'get-launcher-update': { enabled: false },
        'get-games': [show23],
        'get-show23': { ready: true, setUp: true, version: '1.00', folder: 'Q:\\Fixture\\Show23' },
        'get-play': { phase: 'idle' },
        'host-versus': { started: true },
        'join-versus': { started: true },
        'start-versus': true,
        'cancel-versus': true,
        ...overrides
    };
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/mods-view.js', 'app/launcher-update.js',
            'app/match-data-view.js', 'app/versus-view.js', 'app/main.js'],
        backend: { handle(command, payload) {
            requests.push({ command, payload });
            if (command === 'get-versus') return backend.versus(payload, requests);
            const reply = replies[command];
            return typeof reply === 'function' ? reply(payload, requests) : (reply ?? null);
        } }
    });
    const id = name => view.document.getElementById(name);
    const sent = command => requests.filter(item => item.command === command);
    const text = name => id(name).textContent;
    return { ...view, requests, id, sent, text, backend };
}

async function openPage(view) {
    await view.clock.advance(0);
    view.id('versus-open').click();
    await view.clock.advance(0);
}

test('versus: the Head-to-head button needs the feature and an engine that can play it', async () => {
    const capable = open(idle);
    await capable.clock.advance(0);
    assert.equal(capable.id('versus-open').hidden, false);
    assert.equal(capable.text('versus-open'), 'Head-to-head');
    assert.equal(JSON.stringify(capable.sent('get-versus')[0].payload), '{"game":"show23","refresh":false}');

    const older = open({ ...idle, capability: 0 });
    await older.clock.advance(0);
    assert.equal(older.id('versus-open').hidden, true, 'an engine without versus 1 hides the button');

    let reads = 0;
    const checking = open(() => (++reads < 3 ? { ...idle, capability: null, checking: true } : idle));
    await checking.clock.advance(0);
    assert.equal(checking.id('versus-open').hidden, true, 'unknown while the engine is asked');
    await checking.clock.advance(500);
    await checking.clock.advance(500);
    assert.equal(checking.id('versus-open').hidden, false, 'shown once the engine answered');

    const without = open(idle, { 'get-games': [{ ...show23, features: { ...show23.features, versus: false } }] });
    await without.clock.advance(0);
    assert.equal(without.id('versus-open').hidden, true, 'a tile without the feature never shows it');
    assert.equal(without.sent('get-versus').length, 0);
});

test('versus: hosting shows the match codes, a turned-away player, the team reminder and the start', async () => {
    let state = { ...idle };
    const view = open(() => state);
    await openPage(view);
    const { id, text } = view;
    assert.equal(id('versus-panel').hidden, false);
    assert.equal(id('home-hero').hidden, true);
    assert.equal(text('versus-back'), 'MLB The Show 23');
    assert.equal(text('versus-status'), "Host a match, or join your friend's.");
    assert.equal(view.sent('get-versus').some(item => item.payload.refresh === true), true, 'opening asks again');
    assert.equal(id('versus-host').disabled, false);
    assert.equal(id('versus-alert').hidden, true);
    assert.equal(id('versus-help').hidden, false);
    assert.match(text('versus-help'), /Never forward ports 10000 or 10080/);

    id('versus-port').value = '3451';
    state = { ...idle, phase: 'preparing', role: 'host' };
    id('versus-host').click();
    await view.clock.advance(0);
    assert.equal(JSON.stringify(view.sent('host-versus')[0].payload), '{"game":"show23","port":3451}');
    assert.equal(text('versus-status'), 'Reading the match data…');
    assert.equal(id('versus-host').hidden, true);
    assert.equal(id('versus-stop-host').hidden, false);
    assert.equal(id('versus-join').hidden, true);
    assert.equal(id('versus-port').disabled, true);

    state = { ...idle, phase: 'hosting', role: 'host', port: 3451, fingerprint: '1a2b3c4d', addresses: [
        { address: '192.168.1.20', kind: 'lan', code: 'S23-192.168.1.20:3451-1a2b3c4d-0123456789abcdef0123456789abcdef' },
        { address: '100.70.1.2', kind: 'vpn', code: 'S23-100.70.1.2:3451-1a2b3c4d-0123456789abcdef0123456789abcdef' }],
        refused: { reason: 'fingerprint', part: 'engine', address: '192.168.1.31', count: 1 } };
    await view.clock.advance(500);
    assert.equal(text('versus-status'), 'Hosting on port 3451. Waiting for your friend to join…');
    const codes = id('versus-codes').querySelectorAll('li');
    assert.equal(codes.length, 2);
    assert.equal(codes[0].querySelector('.versus-code').textContent, 'S23-192.168.1.20:3451-1a2b3c4d-0123456789abcdef0123456789abcdef');
    assert.equal(codes[0].querySelector('.faint').textContent, 'local network');
    assert.equal(codes[1].querySelector('.faint').textContent, 'VPN');
    assert.equal(text('versus-host-state'), 'A player at 192.168.1.31 was turned away: different match data (Game engine differs).');
    codes[0].querySelector('button').click();
    await view.clock.advance(0);
    assert.equal(view.sent('copy-to-clipboard')[0].payload.text, 'S23-192.168.1.20:3451-1a2b3c4d-0123456789abcdef0123456789abcdef');

    state = { ...state, phase: 'accepted', peer: { address: '192.168.1.30', player: 'Joiner', connection: '57' } };
    await view.clock.advance(500);
    assert.equal(text('versus-status'), 'Joiner (192.168.1.30) joined. Start the match when you are both ready.');
    assert.equal(id('versus-host-state').hidden, true, 'an earlier turned-away player is not shown once someone joined');
    assert.equal(id('versus-teams').hidden, false);
    assert.equal(text('versus-teams-text'), 'Home: Host Player (host). Away: Joiner (joiner). The game does not share the team ' +
        'choice: both of you pick the same two teams in Exhibition, the host on HOME and the joiner on AWAY.');
    assert.equal(id('versus-start').hidden, false);
    id('versus-start').click();
    await view.clock.advance(0);
    assert.equal(view.sent('start-versus').length, 1);
    assert.equal(JSON.stringify(view.sent('start-versus')[0].payload), '{"game":"show23","connection":"57"}');

    state = { ...state, phase: 'starting', playPhase: 'preparing' };
    await view.clock.advance(500);
    assert.equal(text('versus-status'), "Starting your game. Your friend's game starts once yours is running.");
    assert.equal(id('versus-start').hidden, true);
    assert.equal(id('versus-match').hidden, false);
    assert.equal(text('versus-match-text'), 'Waiting for the two games to connect…');

    state = { ...state, phase: 'playing', playPhase: 'playing', addresses: [],
        match: { connected: true, state: 'running', final: false, endReason: 'none' } };
    await view.clock.advance(500);
    assert.equal(text('versus-status'), 'Playing head-to-head.');
    assert.equal(text('versus-match-text'), 'The two games are connected.');
    assert.equal(id('versus-stop-host').hidden, true, 'the game is stopped from Home, not from the lobby');
    assert.equal(id('versus-teams').hidden, false);

    state = { ...idle, role: 'host', outcome: 'opponentQuit', match: { connected: true, final: true, endReason: 'QUIT_ON' } };
    await view.clock.advance(500);
    assert.equal(text('versus-match-text'), 'Match over: your opponent quit.');
    assert.equal(id('versus-teams').hidden, true);
    assert.equal(id('versus-host').hidden, false);
    assert.equal(id('versus-done').hidden, false);
    id('versus-done').click();
    await view.clock.advance(0);
    assert.equal(view.sent('cancel-versus').length, 1);
});

test('versus: joining by code, waiting for the host, and the refusals in player words', async () => {
    let state = { ...idle };
    const view = open(() => state);
    await openPage(view);
    const { id, text } = view;
    id('versus-target').value = ' S23-192.168.1.20-1a2b3c4d-0123456789abcdef0123456789abcdef ';
    state = { ...idle, phase: 'connecting', role: 'join', peer: { address: '192.168.1.20', player: '' } };
    id('versus-join').click();
    await view.clock.advance(0);
    assert.equal(view.sent('join-versus')[0].payload.target, ' S23-192.168.1.20-1a2b3c4d-0123456789abcdef0123456789abcdef ');
    assert.equal(text('versus-status'), 'Connecting to 192.168.1.20…');
    assert.equal(id('versus-leave').hidden, false);
    assert.equal(id('versus-target').disabled, true);

    state = { ...state, phase: 'accepted', peer: { address: '192.168.1.20', player: 'Hosting Friend' } };
    await view.clock.advance(500);
    assert.equal(text('versus-status'), "You joined Hosting Friend's match. Waiting for the host to start it.");
    assert.match(text('versus-teams-text'), /^Home: Hosting Friend \(host\)\. Away: Host Player \(joiner\)\./);
    assert.equal(id('versus-start').hidden, true, 'only the host starts');
    id('versus-leave').click();
    await view.clock.advance(0);
    assert.equal(view.sent('cancel-versus').length, 1);

    const cases = [
        [{ error: 'fingerprint', errorPart: 'pack-2' }, 'Different match data: Mod 2 differs. Compare Match data with your friend.'],
        [{ error: 'fingerprint', errorPart: 'engine' }, 'Different match data: Game engine differs. Compare Match data with your friend.'],
        [{ error: 'codeMismatch' }, "Your match data differs from the host's: the match code does not match. Compare Match data with your friend."],
        [{ error: 'protocol', hostProtocol: 1 }, 'The two launchers speak different lobby versions (host 1, this one 2). Both of you need a current launcher.'],
        [{ error: 'unreachable' }, "Could not reach the host. Check the address, that your friend is hosting, and the host's firewall."],
        [{ error: 'busy' }, 'The host already has a player.'],
        [{ error: 'invitation' }, 'The invitation did not match. Ask the host for the current match code.'],
        [{ error: 'udpPort', port: 3450 }, 'UDP port 3450 is already in use on this PC. Close the other program, or both of you choose another port.'],
        [{ error: 'oldLauncher' }, 'The show23-pc launcher is running. Close it first.'],
        [{ error: 'changed' }, 'The match data changed before the start. Host or join again.'],
        [{ error: 'somethingNew' }, 'The host turned the request down.']
    ];
    for (const [fields, words] of cases) {
        state = { ...idle, role: 'join', ...fields };
        await view.clock.advance(500);
        assert.equal(id('versus-alert').hidden, false, JSON.stringify(fields));
        assert.equal(text('versus-alert-text'), words);
        assert.equal(id('versus-join').hidden, false);
        assert.equal(id('versus-match').hidden, true, 'a refusal is not a match result');
    }
});

test('versus: busy tiles, a bad port and an engine without the capability keep both panels closed', async () => {
    let state = { ...idle, blocked: 'play' };
    const view = open(() => state, { 'host-versus': { started: false, error: 'active' } });
    await openPage(view);
    const { id, text } = view;
    assert.equal(text('versus-status'), 'Stop Play first.');
    assert.equal(id('versus-host').disabled, true);
    assert.equal(id('versus-join').disabled, true);
    for (const [blocked, words] of [['cards', 'Wait for the special-card import to finish.'],
        ['runtime', 'The game engine and server are in use or being changed. Try again when that has finished.'],
        ['setup', 'Set up the game first.'], ['oldLauncher', 'The show23-pc launcher is running. Close it first.']]) {
        state = { ...idle, blocked };
        await view.clock.advance(500);
        assert.equal(text('versus-status'), words);
        assert.equal(id('versus-host').disabled, true);
    }

    state = { ...idle };
    await view.clock.advance(500);
    id('versus-port').value = '80';
    id('versus-host').click();
    await view.clock.advance(0);
    assert.equal(view.sent('host-versus').length, 0, 'a bad port is refused before anything starts');
    assert.equal(text('versus-alert-text'), 'Choose a port from 1024 to 65535.');
    id('versus-port').value = '3450';
    id('versus-host').click();
    await view.clock.advance(0);
    assert.equal(view.sent('host-versus').length, 1);
    assert.equal(text('versus-alert-text'), 'A match is already in progress.');

    state = { ...idle, capability: 0 };
    await view.clock.advance(500);
    assert.equal(text('versus-status'), 'This game engine cannot play head-to-head.');
    assert.equal(id('versus-host').disabled, true);
    assert.equal(id('versus-join').disabled, true);

    id('versus-match-data').click();
    await view.clock.advance(0);
    assert.equal(id('match-data-dialog').hidden, false, 'Match data opens from the page');
    assert.equal(view.sent('get-match-data')[0].payload.game, 'show23');
});

test('versus: leaving the page while idle stops polling, a running match keeps being followed', async () => {
    let state = { ...idle };
    const view = open(() => state);
    await openPage(view);
    view.id('versus-back').click();
    await view.clock.advance(0);
    assert.equal(view.id('versus-panel').hidden, true);
    assert.equal(view.id('home-hero').hidden, false);
    await view.clock.advance(500);
    const before = view.sent('get-versus').length;
    await view.clock.advance(2000);
    assert.equal(view.sent('get-versus').length, before, 'no polling while idle and hidden');

    view.id('versus-open').click();
    await view.clock.advance(0);
    state = { ...idle, phase: 'playing', role: 'join', playPhase: 'playing', match: { connected: false } };
    await view.clock.advance(500);
    view.id('versus-back').click();
    await view.clock.advance(0);
    const playing = view.sent('get-versus').length;
    await view.clock.advance(1500);
    assert.equal(view.sent('get-versus').length > playing, true, 'a running match is followed from Home too');
    state = { ...idle, role: 'join', outcome: 'connectionLost' };
    await view.clock.advance(500);
    view.id('versus-open').click();
    await view.clock.advance(0);
    assert.equal(view.text('versus-match-text'), 'Match over: the connection to your opponent was lost.');
});

test('versus: every head-to-head string exists in every language', () => {
    const context = { window: {}, document: { documentElement: {}, querySelectorAll: () => [] } };
    vm.createContext(context);
    vm.runInContext(fs.readFileSync(path.resolve(__dirname, '../../launcher-ui/assets/js/core/i18n.js'), 'utf8'), context);
    const i18n = context.window.LauncherI18n;
    const keys = [];
    const walk = (value, prefix) => {
        for (const [key, child] of Object.entries(value)) {
            if (typeof child === 'string') keys.push(prefix + key);
            else walk(child, prefix + key + '.');
        }
    };
    i18n.setLanguage('en');
    const source = fs.readFileSync(path.resolve(__dirname, '../../launcher-ui/assets/js/core/i18n.js'), 'utf8');
    const english = JSON.parse('{' + /"versus": (\{[\s\S]*?\n {12}\})/.exec(source)[0] + '}').versus;
    walk(english, 'versus.');
    keys.push('play.versusChanged');
    assert.equal(keys.length > 90, true, String(keys.length));
    for (const language of ['fr', 'es', 'ru']) {
        i18n.setLanguage(language);
        for (const key of keys) {
            i18n.setLanguage('en');
            const fallback = i18n.t(key);
            i18n.setLanguage(language);
            const value = i18n.t(key);
            assert.notEqual(value, key, `${language} is missing ${key}`);
            if (!['versus.port', 'versus.kind.vpn', 'versus.kind.internet', 'versus.kind.test', 'versus.match.title'].includes(key) && !/^S23/.test(fallback))
                assert.notEqual(value, fallback, `${language} has the English text for ${key}`);
        }
    }
    // Every reason the launcher sends has words.
    for (const id of ['oldLauncher', 'play', 'cards', 'setupBusy', 'verify', 'runtime', 'runtimeNotReady', 'setup',
        'matchData', 'capability', 'udpPort', 'lobbyPort', 'network', 'port', 'code', 'otherGame', 'codeMismatch',
        'address', 'unreachable', 'timeout', 'closed', 'invalid', 'protocol', 'title', 'fingerprint', 'busy', 'changed',
        'hostFailed', 'canceled', 'playFailed', 'active', 'unknown'])
        assert.equal(keys.includes('versus.error.' + id), true, id);
});

test('versus: the developer setting exposes the page and hides it again when turned off', async () => {
    let enabled = false;
    const view = open(idle, {
        'get-settings': () => ({ playerName: 'Host Player', language: 'en', offline: true, channel: 'stable',
            developerVersus: enabled, testInstance: false }),
        'get-games': () => [{ ...show23, features: { ...show23.features, versus: enabled } },
            { key: 'show24', displayName: 'MLB The Show 24', commands: { status: 'get-show24' } }],
        'save-setting': payload => {
            if (payload.key === 'developerVersus') enabled = payload.value === 'true';
            return true;
        }
    });
    await view.clock.advance(0);
    const { id } = view;
    assert.equal(id('versus-open').hidden, true, 'off by default');
    assert.equal(id('developer-versus').checked, false);
    assert.equal(id('developer-versus').disabled, false);
    assert.equal(view.sent('get-versus').length, 0);
    id('developer-versus').checked = true;
    id('developer-versus').dispatchEvent(new view.window.Event('change'));
    await view.clock.advance(0);
    await view.clock.advance(0);
    assert.equal(JSON.stringify(view.sent('save-setting')[0].payload), '{"key":"developerVersus","value":"true"}');
    assert.equal(view.sent('get-games').length >= 2, true, 'the tiles are read again');
    assert.equal(id('developer-versus').checked, true);
    assert.equal(id('versus-open').hidden, false, 'Head-to-head appears');
    id('versus-open').click();
    await view.clock.advance(0);
    assert.equal(id('versus-panel').hidden, false);
    id('show24').click();
    await view.clock.advance(0);
    id('settings').click();
    id('developer-versus').checked = false;
    id('developer-versus').dispatchEvent(new view.window.Event('change'));
    await view.clock.advance(0);
    id('show23').click();
    await view.clock.advance(0);
    assert.equal(id('versus-panel').hidden, true);
    assert.equal(id('match-data-open').hidden, true);
});
