const assert = require('node:assert/strict');
const { page, test } = require('./harness');

// MLB The Show 24 "Play online" (PvP Beta 1): the switch on the game page, gated by the set's
// pvp-online-v1 capability, the online name, and the Play refusals when the online setup fails.
const show24 = {
    key: 'show24', displayName: 'MLB The Show 24', titleId: 'CUSA43942', playableVersion: '1.00', state: 'setUp',
    art: { card: 'show24-card.png', banner: 'show23-banner.png', thumb: 'show24-thumb.png' },
    features: { cardImport: true, mods: true, unlockAllCards: true, removeCopy: false, versions: false, matchData: false,
        versus: false, setupPackages: false, runtimeChannel: true },
    commands: {
        status: 'get-show24', setup: 'setup-show24', setupStatus: 'get-show24-setup', cancelSetup: 'cancel-show24-setup',
        play: 'play-show24', playStatus: 'get-show24-play', stopPlay: 'stop-show24-play', verify: 'verify-show24',
        verifyStatus: 'get-show24-verify', repair: 'repair-show24-runtime', changeRuntime: 'change-show24-runtime',
        runtimeStatus: 'get-show24-runtime-repair'
    }
};
const ready = { ready: true, setUp: true, version: '1.00', folder: 'Q:\\Show24' };
const LANGUAGES = ['en', 'fr', 'es', 'ru'];
const KEYS = ['online.title', 'online.switch', 'online.help', 'online.moreDetails', 'online.moreDetailsFailed',
    'online.name', 'online.nameHelp', 'online.needsOnline',
    'online.nextPlay', 'online.needsName', 'online.abandonedMatch', 'play.onlineName', 'play.onlineLaunch', 'play.onlineTimeout',
    'play.onlineExit', 'play.onlineOutput', 'play.offlineNotice', 'play.offlineReason.onlineName',
    'play.offlineReason.onlineService', 'play.offlineReason.onlineLaunch', 'play.offlineReason.onlineOutput',
    'play.offlineReason.onlineTimeout', 'play.offlineReason.onlineExit'];

function open(overrides = {}) {
    const requests = [];
    const replies = {
        'get-settings': { playerName: 'Local_Batter', language: 'en', channel: 'stable' },
        'get-launcher-update': { enabled: false },
        'get-games': [show24],
        'get-show24': { ...ready, online: { offered: true, enabled: false, connected: true } },
        'get-show24-play': { phase: 'idle' },
        ...overrides
    };
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/mods-view.js', 'app/launcher-update.js', 'app/game-channel-view.js', 'app/main.js'],
        backend: { handle(command, payload) {
            requests.push({ command, payload });
            const reply = replies[command];
            return typeof reply === 'function' ? reply(requests, payload) : (reply ?? null);
        } }
    });
    const id = name => view.document.getElementById(name);
    const sent = command => requests.filter(item => item.command === command);
    return { ...view, requests, id, sent, replies };
}

async function show(view) {
    await view.clock.advance(0);
    view.id('show24').click();
    await view.clock.advance(0);
}

test('show24 online: a set without pvp-online-v1 hides the switch', async () => {
    for (const online of [{ offered: false }, undefined]) {
        const view = open({ 'get-show24': { ...ready, online } });
        await show(view);
        assert.equal(view.id('online-panel').hidden, true);
        assert.equal(view.id('play').disabled, false);
    }
});

test('show24 online: the switch is off by default, saves, and says nothing of later modes', async () => {
    let enabled = false;
    const view = open({
        'get-show24': () => ({ ...ready, online: { offered: true, enabled, connected: true } }),
        'set-show24-online': (_requests, payload) => { enabled = payload.enabled; return true; }
    });
    await show(view);
    const toggle = view.id('online-play');
    assert.equal(view.id('online-panel').hidden, false);
    assert.equal(toggle.checked, false);
    assert.equal(toggle.disabled, false);
    assert.equal(view.id('online-status').hidden, true);
    assert.equal(view.id('online-name').value, 'Local_Batter');
    const text = view.id('online-panel').textContent;
    assert.match(text, /Play online/);
    assert.match(text, /Diamond Dynasty/);
    assert.match(text, /You only meet players with the same version, roster mods, face import and downloaded cards\./);
    assert.doesNotMatch(text, /Ranked|Battle Royale/);
    toggle.checked = true;
    toggle.dispatchEvent(new view.window.Event('change', { bubbles: true }));
    await view.clock.advance(0);
    assert.equal(JSON.stringify(view.sent('set-show24-online').map(item => item.payload)), '[{"enabled":true}]');
    assert.equal(toggle.checked, true);
    assert.equal(toggle.disabled, false);
    assert.equal(view.id('online-status').hidden, true);
});

test('show24 online: offline or without a network the switch keeps its setting and says why', async () => {
    const view = open({ 'get-show24': { ...ready, online: { offered: true, enabled: true, connected: false } } });
    await show(view);
    assert.equal(view.id('online-play').checked, true);
    assert.equal(view.id('online-play').disabled, false);
    assert.equal(view.id('online-status').textContent,
        'Online play needs the launcher online (Offline mode off) and a network connection. Until then, Play starts the game without online play.');
    assert.equal(view.id('play').disabled, false);
});

test('show24 online: the switch cannot change while Show 24 plays', async () => {
    const view = open({
        'get-show24': { ...ready, online: { offered: true, enabled: true, connected: true } },
        'get-show24-play': { phase: 'playing' },
        'play-show24': true
    });
    await show(view);
    view.id('play').click();
    await view.clock.advance(0);
    assert.equal(view.id('online-play').disabled, true);
    assert.equal(view.id('online-status').textContent, 'Changes apply the next time you Play.');
});

test('show24 online: the match banner follows the server and Play in all four languages', async () => {
    const texts = [];
    for (const language of LANGUAGES) {
        let playing = false;
        let match = { state: 'none' };
        const view = open({
            'get-settings': { playerName: 'Local_Batter', language, channel: 'stable' },
            'get-show24': { ...ready, online: { offered: true, enabled: true, connected: true } },
            'play-show24': () => { playing = true; return true; },
            'get-show24-play': () => playing ? { phase: 'playing', online: true } : { phase: 'idle', online: false },
            'get-show24-match': () => match
        });
        await show(view);
        const banner = view.id('show24-abandoned-match');
        assert.equal(banner.hidden, true);
        assert.equal(view.sent('get-show24-match').length, 0);
        view.id('play').click();
        await view.clock.advance(0);
        assert.equal(view.sent('get-show24-match').length, 1);
        assert.equal(banner.hidden, true);
        match = { state: 'abandoned', mode: 'dd_casual', since: 1, message: 'Fixture server message' };
        await view.clock.advance(5900);
        assert.equal(view.sent('get-show24-match').length, 1);
        await view.clock.advance(100);
        assert.equal(banner.hidden, false);
        assert.equal(banner.textContent, view.window.LauncherI18n.t('online.abandonedMatch'));
        assert.equal(view.id('stop-play').disabled, false);
        texts.push(banner.textContent);
        match = { state: 'none' };
        await view.clock.advance(6000);
        assert.equal(banner.hidden, true);
        match = { state: 'abandoned', mode: 'dd_casual', since: 1 };
        await view.clock.advance(6000);
        assert.equal(banner.hidden, false);
        playing = false;
        await view.clock.advance(250);
        assert.equal(banner.hidden, true);
        assert.equal(banner.textContent, '');
        await view.clock.advance(6000);
        assert.equal(view.sent('get-show24-match').length, 4);
    }
    assert.equal(new Set(texts).size, LANGUAGES.length);
    assert.equal(texts[0], 'Your online game stopped responding. Press Stop to leave; nothing is recorded.');
});

test('show24 online: offline Play and sets without the capability never poll for a match', async () => {
    for (const online of [
        { offered: false }, { offered: true, enabled: false, connected: true },
        { offered: true, enabled: true, connected: false }
    ]) {
        const view = open({
            'get-show24': { ...ready, online },
            'play-show24': true,
            'get-show24-play': { phase: 'playing', online: false }
        });
        await show(view);
        view.id('play').click();
        await view.clock.advance(13000);
        assert.equal(view.id('stop-play').hidden, false);
        assert.equal(view.id('show24-abandoned-match').hidden, true);
        assert.equal(view.sent('get-show24-match').length, 0);
    }
});

test('show24 online: a failed save is reported and the saved state is kept', async () => {
    const view = open({ 'set-show24-online': false });
    await show(view);
    const toggle = view.id('online-play');
    toggle.checked = true;
    toggle.dispatchEvent(new view.window.Event('change', { bubbles: true }));
    await view.clock.advance(0);
    assert.equal(toggle.checked, false);
    assert.equal(view.id('online-status').hidden, false);
});

test('show24 online: no name asks for one before Play, and the field validates and saves it', async () => {
    let settings = { language: 'en', channel: 'stable', playerName: '' };
    const view = open({
        'get-settings': () => settings,
        'get-show24': { ...ready, online: { offered: true, enabled: true, connected: true } },
        'suggest-player-name': 'Owner',
        'save-setting': (_requests, payload) => {
            if (payload.key !== 'playerName') return false;
            settings = { ...settings, playerName: payload.value };
            return true;
        },
        'play-show24': true
    });
    await show(view);
    const nameSaves = () => view.sent('save-setting').filter(item => item.payload.key === 'playerName');
    assert.equal(view.id('online-status').textContent, 'Save an online name to play online.');
    assert.equal(view.id('online-name').value, '');
    // The field refuses what the server would refuse, while typing and on save.
    view.id('online-name').value = 'Bad Name';
    view.id('online-name').dispatchEvent(new view.window.Event('input', { bubbles: true }));
    assert.match(view.id('online-name-status').textContent, /space/);
    view.id('save-online-name').click();
    await view.clock.advance(0);
    assert.equal(nameSaves().length, 0);
    view.id('online-name').value = 'ab';
    view.id('save-online-name').click();
    await view.clock.advance(0);
    assert.equal(nameSaves().length, 0);
    // Play first asks for a name, as for any game without one.
    view.id('play').click();
    await view.clock.advance(0);
    assert.equal(view.id('player-name-dialog').hidden, false);
    view.id('first-player-name').value = 'Online_Batter';
    view.id('save-player-name-play').click();
    await view.clock.advance(0);
    assert.equal(JSON.stringify(view.sent('play-show24').map(item => item.payload)), '[{"playerName":"Online_Batter"}]');
    assert.equal(view.id('online-name').value, 'Online_Batter');
    view.id('online-name').value = 'Second-Name';
    view.id('save-online-name').click();
    await view.clock.advance(0);
    assert.equal(nameSaves().at(-1).payload.value, 'Second-Name');
    assert.equal(view.id('online-name-status').textContent, 'Player name saved.');
    assert.equal(view.id('player-name').value, 'Second-Name');
});

test('show24 online: a Play that fell back to offline says why in all four languages', async () => {
    const texts = [];
    for (const language of LANGUAGES) {
        const view = open({
            'get-settings': { playerName: 'Local_Batter', language, channel: 'stable' },
            'play-show24': true,
            'get-show24-play': { phase: 'idle', online: false, onlineNotice: 'onlineExit' }
        });
        await show(view);
        view.id('play').click();
        await view.clock.advance(0);
        const line = view.id('play-online-notice');
        assert.equal(line.hidden, false);
        assert.equal(line.textContent, view.window.LauncherI18n.t('play.offlineNotice',
            { reason: view.window.LauncherI18n.t('play.offlineReason.onlineExit') }));
        if (language === 'en') assert.equal(line.textContent, 'Playing offline this time: online play could not start.');
        texts.push(line.textContent);
    }
    assert.equal(new Set(texts).size, LANGUAGES.length);
    assert.equal(texts[0], 'Playing offline this time: online play could not start.');

    // No notice from the backend: the line stays away.
    const clean = open({ 'play-show24': true, 'get-show24-play': { phase: 'idle' } });
    await show(clean);
    clean.id('play').click();
    await clean.clock.advance(0);
    assert.equal(clean.id('play-online-notice').hidden, true);
    assert.equal(clean.id('play-online-notice').textContent, '');
});

test('show24 online: a failed online setup names the reason and how to play offline', async () => {
    for (const [result, code, expected] of [
        ['onlineExit', 1, /could not set up online play \(exit code 1\)/],
        ['onlineTimeout', 0, /within 30 seconds/],
        ['onlineOutput', 0, /could not be used/],
        ['onlineLaunch', 0, /Could not start the local server/],
        ['onlineName', 0, /valid player name/]
    ]) {
        let phase = 'checking';
        const view = open({
            'play-show24': true,
            'get-show24-play': () => {
                const reply = phase === 'idle' ? { phase, result, code, log: code ? 'cannot configure the friend runtime' : '' } : { phase };
                phase = 'idle';
                return reply;
            }
        });
        await show(view);
        view.id('play').click();
        await view.clock.advance(1000);
        const message = view.id('play-result-text').textContent;
        assert.match(message, expected);
        assert.match(message, /turn off “Play online” to play offline/i);
        if (code) assert.equal(view.id('play-result-log').textContent, 'cannot configure the friend runtime');
    }
});

test('show24 online: More details opens the page for the launcher language', async () => {
    const pages = {
        en: 'https://theshowpc.aethyrion.org/online.html',
        fr: 'https://theshowpc.aethyrion.org/fr/online.html',
        es: 'https://theshowpc.aethyrion.org/es/online.html',
        ru: 'https://theshowpc.aethyrion.org/ru/online.html'
    };
    for (const language of LANGUAGES) {
        const view = open({
            'get-settings': { playerName: 'Local_Batter', language, channel: 'stable' },
            'open-online-help': true
        });
        await show(view);
        const link = view.id('online-more-details');
        assert.equal(link.hidden, false);
        assert.equal(link.textContent, view.window.LauncherI18n.t('online.moreDetails'));
        link.click();
        await view.clock.advance(0);
        const sent = view.sent('open-online-help').at(-1);
        assert.equal(sent.payload.url, pages[language]);
    }
});

test('show24 online: every string exists in all four languages', async () => {
    const view = open();
    await show(view);
    const i18n = view.window.LauncherI18n;
    const seen = {};
    for (const language of LANGUAGES) {
        i18n.setLanguage(language);
        for (const key of KEYS) {
            const text = i18n.t(key, { code: 1 });
            assert.notEqual(text, key, `${language} ${key}`);
            (seen[key] ||= new Set()).add(text);
            assert.doesNotMatch(text, /Ranked|Battle Royale/, `${language} ${key}`);
            if (key === 'online.help') assert.match(text, /^[^\n]+\.\n[^\n]+\.$/, language); // two lines
        }
        i18n.applyStaticTranslations();
        assert.equal(view.id('online-play').labels?.[0]?.textContent ?? view.document.querySelector('label[for="online-play"]').textContent,
            i18n.t('online.switch'));
    }
    for (const key of KEYS) assert.equal(seen[key].size, 4, key);
});

test('show24 online: a slow server stop shows the saving status and keeps Play unavailable', async () => {
    let play = { phase: 'saving' };
    const view = open({ 'get-show24-play': () => play, 'play-show24': true });
    await show(view);
    view.id('play').click();
    await view.clock.advance(0);
    assert.equal(view.id('play').hidden, true);
    assert.equal(view.id('stop-play').hidden, false);
    assert.equal(view.id('stop-play').disabled, true);
    assert.equal(view.id('stop-play').textContent, 'Saving your match result…');
    assert.equal(view.id('game-state').textContent, 'Saving your match result…');
    assert.match(view.id('play-saving').textContent, /finishing the last online game/);
    assert.doesNotMatch(view.id('play-saving').textContent, /launcher closes/);
    // The wait passed and the server was stopped: said plainly afterwards.
    play = { phase: 'idle', result: 'stopped', code: 0, log: '', serverStopTimedOut: true };
    await view.clock.advance(1000);
    assert.equal(view.id('play-saving').hidden, true);
    assert.equal(view.id('stop-play').hidden, true);
    assert.equal(view.id('play-result-text').textContent,
        'Play stopped. The local server didn’t finish in time and was stopped.');
    for (const language of ['fr', 'es', 'ru']) {
        view.window.LauncherI18n.setLanguage(language);
        for (const key of ['saving', 'savingHelp', 'closingAfterSave', 'serverStopTimedOut', 'closeNowTitle', 'closeNowBody', 'closeNow'])
            assert.notEqual(view.window.LauncherI18n.t('play.' + key), 'play.' + key, `${language} ${key}`);
    }
});

test('show24 online: closing during the save keeps the window, closes after it, and asks once to cut it short', async () => {
    let play = { phase: 'playing' };
    let working = true;
    const closes = [];
    const view = open({
        'get-show24-play': () => play,
        'play-show24': true,
        'get-close-work': () => ({ play: working }),
        'close': (_requests, payload) => {
            closes.push(JSON.stringify(payload));
            return payload?.confirmed && !payload.force && working ? { pending: true } : null;
        }
    });
    const boxes = [];
    view.window.showMessageBox = async (title, body) => { boxes.push(title + ' | ' + body); return 1; };
    await show(view);
    view.id('play').click();
    await view.clock.advance(0);
    // Close: the usual Play confirmation, then the window stays while the server saves.
    play = { phase: 'saving' };
    await view.window.requestLauncherClose();
    await view.clock.advance(500);
    assert.equal(boxes.length, 1);
    assert.match(boxes[0], /^Stop playing and close\?/);
    assert.deepEqual(closes, ['{"confirmed":true}']);
    assert.match(view.id('play-saving').textContent, /The launcher closes when this is done\./);
    // Closing again during the wait asks once whether to close now.
    await view.window.requestLauncherClose();
    await view.clock.advance(0);
    assert.equal(boxes.length, 2);
    assert.match(boxes[1], /^Close now\? \| The local server is still saving your match result/);
    assert.equal(closes.at(-1), '{"confirmed":true,"force":true}');
    // Without that choice, the launcher closes itself when Play has ended.
    closes.length = 0;
    const later = open({
        'get-show24-play': () => play,
        'play-show24': true,
        'get-close-work': () => ({ play: working }),
        'close': (_requests, payload) => {
            closes.push(JSON.stringify(payload));
            return payload?.confirmed && working ? { pending: true } : null;
        }
    });
    later.window.showMessageBox = async () => 1;
    working = true;
    play = { phase: 'saving' };
    await show(later);
    await later.window.requestLauncherClose();
    await later.clock.advance(1000);
    assert.deepEqual(closes, ['{"confirmed":true}']);
    working = false;
    play = { phase: 'idle', result: 'stopped', code: 0, log: '' };
    await later.clock.advance(1000);
    assert.deepEqual(closes, ['{"confirmed":true}', '{"confirmed":true}']);
});

for (const force of [true, false]) {
    test(`show24 online: after 90 seconds the close prompt can ${force ? 'force close' : 'keep waiting'}`, async () => {
        let working = true;
        const closes = [];
        const view = open({
            'get-close-work': () => ({ play: working }),
            'close': (_requests, payload) => {
                closes.push(JSON.stringify(payload));
                return !payload.force && working ? { pending: true } : null;
            }
        });
        const boxes = [];
        view.window.showMessageBox = async title => {
            boxes.push(title);
            return boxes.length === 1 || force ? 1 : 0;
        };
        await show(view);
        await view.window.requestLauncherClose();
        await view.clock.advance(89999);
        assert.deepEqual(boxes, ['Stop playing and close?']);
        assert.deepEqual(closes, ['{"confirmed":true}']);

        await view.clock.advance(1);
        assert.deepEqual(boxes, ['Stop playing and close?', 'Close now?']);
        if (force) {
            assert.deepEqual(closes, ['{"confirmed":true}', '{"confirmed":true,"force":true}']);
        } else {
            await view.clock.advance(90000);
            assert.equal(boxes.length, 2);
            assert.deepEqual(closes, ['{"confirmed":true}']);
            working = false;
            await view.clock.advance(250);
            assert.deepEqual(closes, ['{"confirmed":true}', '{"confirmed":true}']);
        }
    });
}
