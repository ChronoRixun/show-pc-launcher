const assert = require('node:assert/strict');
const { page, test } = require('./harness');

// Discord Rich Presence: Settings > General "Show what you're playing on Discord" in four languages,
// and the one-time notice on the game page after the first Play.

const show23 = {
    key: 'show23', displayName: 'MLB The Show 23', titleId: 'CUSA35521', state: 'setUp',
    art: { card: 'show23-card.png', banner: 'show23-banner.png', thumb: 'show23-thumb.png' },
    features: { cardImport: true, mods: true, unlockAllCards: true, removeCopy: true, versions: true, matchData: true },
    commands: {
        status: 'get-show23', setup: 'setup-show23', setupStatus: 'get-setup-inputs', cancelSetup: 'cancel-setup',
        play: 'play-show23', playStatus: 'get-play', stopPlay: 'stop-play', verify: 'verify-show23',
        verifyStatus: 'get-verify', repair: 'repair-runtime', changeRuntime: 'change-runtime', runtimeStatus: 'get-runtime-repair'
    }
};

const ready = { ready: true, setUp: true, version: '1.00', folder: 'Q:\\Fixture\\Show23' };

function open(overrides = {}) {
    const requests = [];
    const replies = {
        'get-settings': { playerName: 'Player', language: 'en', offline: true, channel: 'stable',
            discordPresence: true, discordPresenceNotice: true },
        'get-launcher-update': { enabled: false },
        'get-games': [show23],
        'get-show23': ready,
        'get-play': { phase: 'idle', result: 'finished' },
        'play-show23': true,
        'save-setting': true,
        ...overrides
    };
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/mods-view.js', 'app/launcher-update.js', 'app/main.js'],
        backend: { handle(command, payload) {
            requests.push({ command, payload });
            const reply = replies[command];
            return typeof reply === 'function' ? reply(requests, payload) : (reply ?? null);
        } }
    });
    const id = name => view.document.getElementById(name);
    const sent = command => requests.filter(item => item.command === command);
    return { ...view, requests, id, sent };
}

async function pressPlay(view) {
    view.id('play').click();
    await view.clock.advance(0);
}

test('discord presence: the setting has its label, one-line hint and notice in four languages', async () => {
    const view = open();
    await view.clock.advance(0);
    const i18n = view.window.LauncherI18n;
    const english = {};
    for (const language of ['en', 'fr', 'es', 'ru']) {
        i18n.setLanguage(language);
        for (const key of ['presence', 'presenceHelp', 'notice']) {
            const text = i18n.t('discord.' + key);
            assert.notEqual(text, 'discord.' + key, `${language} ${key}`);
            if (language === 'en') english[key] = text;
            else assert.notEqual(text, english[key], `${language} ${key} is translated`);
        }
        assert.match(i18n.t('discord.notice'), /Discord/, language);
    }
    i18n.setLanguage('en');
    i18n.applyStaticTranslations();
    assert.equal(view.document.querySelector('[data-i18n="discord.presence"]').textContent, english.presence);
    assert.match(view.id('discord-presence-help').textContent, /Nothing else is shared/);
});

test('discord presence: the setting is on by default and saves both ways', async () => {
    const view = open();
    await view.clock.advance(0);
    assert.equal(view.id('discord-presence').checked, true);

    view.id('discord-presence').checked = false;
    view.id('discord-presence').dispatchEvent(new view.window.Event('change', { bubbles: true }));
    await view.clock.advance(0);
    assert.equal(save_payload(view, 'discordPresence').value, 'false');

    const offView = open({ 'get-settings': { playerName: 'Player', language: 'en', offline: true,
        channel: 'stable', discordPresence: false, discordPresenceNotice: false } });
    await offView.clock.advance(0);
    assert.equal(offView.id('discord-presence').checked, false);
    offView.id('discord-presence').checked = true;
    offView.id('discord-presence').dispatchEvent(new offView.window.Event('change', { bubbles: true }));
    await offView.clock.advance(0);
    assert.equal(save_payload(offView, 'discordPresence').value, 'true');
});

function save_payload(view, key) {
    return view.requests.filter(row => row.command === 'save-setting' && row.payload && row.payload.key === key).at(-1).payload;
}

test('discord presence: the notice appears after the first Play, dismisses, and does not come back', async () => {
    const view = open();
    await view.clock.advance(0);
    assert.equal(view.id('discord-presence-notice').hidden, true);

    await pressPlay(view);
    assert.equal(view.id('discord-presence-notice').hidden, false);
    assert.match(view.id('discord-presence-notice').textContent, /Discord now shows which MLB The Show game/);

    view.id('discord-presence-notice-dismiss').click();
    await view.clock.advance(0);
    assert.equal(view.id('discord-presence-notice').hidden, true);
    const dismissed = view.sent('save-setting').find(row => row.payload.key === 'discordPresenceNotice');
    assert.equal(dismissed.payload.value, 'dismissed');

    await pressPlay(view);
    assert.equal(view.id('discord-presence-notice').hidden, true);
});

test('discord presence: no notice while the setting is off', async () => {
    const view = open({ 'get-settings': { playerName: 'Player', language: 'en', offline: true,
        channel: 'stable', discordPresence: false, discordPresenceNotice: true } });
    await view.clock.advance(0);
    await pressPlay(view);
    assert.equal(view.id('discord-presence-notice').hidden, true);
});
