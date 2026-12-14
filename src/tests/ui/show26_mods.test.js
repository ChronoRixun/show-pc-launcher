const assert = require('node:assert/strict');
const { page, test } = require('./harness');

const preview = {
    key: 'show26', displayName: 'MLB The Show 26', titleId: 'PPSA30630', playableVersion: '01.018.000',
    state: 'setUp', features: { preview: true, versus: false, runtimeChannel: true },
    commands: {
        status: 'get-show26', setup: 'setup-show26', setupStatus: 'get-show26-setup',
        cancelSetup: 'cancel-show26-setup',
        play: 'play-show26', playStatus: 'get-show26-play', stopPlay: 'stop-show26-play',
        verify: 'verify-show26', verifyStatus: 'get-show26-verify',
        cards: 'fetch-show26-cards', cardsStatus: 'get-show26-cards', cancelCards: 'cancel-show26-cards'
    }
};

const set_up = { ready: true, setUp: true, sourcePath: 'Q:\\app0' };

function open(status, overrides = {}) {
    const requests = [];
    const replies = {
        'get-games': [preview],
        'get-settings': { language: 'en', playerName: 'Player' },
        'get-show26': () => status,
        'get-show26-play': { phase: 'idle' },
        'get-launcher-update': { enabled: false },
        'get-mods': { installed: true, supported: true, folder: 'Q:\\show26\\data\\mods', mods: [] },
        ...overrides
    };
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/mods-view.js', 'app/launcher-update.js',
            'app/game-channel-view.js', 'app/main.js'],
        backend: { handle(command, payload) {
            requests.push({ command, payload });
            const reply = replies[command];
            return typeof reply === 'function' ? reply(requests, payload) : (reply ?? null);
        } }
    });
    const id = name => view.document.getElementById(name);
    return { ...view, id, requests };
}

async function ready(view) {
    for (let i = 0; i < 6; i++) await view.clock.advance(0);
}

test('show26 mods: the Mods page follows the mod-overlay-v1 capability only', async () => {
    const listed = open({ ...set_up, modsKnown: true, mods: true });
    await ready(listed);
    assert.equal(listed.id('mods').hidden, false);

    const unsupported = open({ ...set_up, modsKnown: true, mods: false });
    await ready(unsupported);
    assert.equal(unsupported.id('mods').hidden, true);

    // A package that never lists capabilities answers modsKnown false: no page, and the page asks again.
    const unknown = open({ ...set_up, modsKnown: false, mods: false });
    await ready(unknown);
    assert.equal(unknown.id('mods').hidden, true);
    const polled = () => unknown.requests.filter(item => item.command === 'get-show26').length;
    const before = polled();
    await unknown.clock.advance(1000);
    assert.ok(polled() > before);
    // The poller stops by itself after its bounded attempts.
    await unknown.clock.advance(20000);
    const stopped = polled();
    await unknown.clock.advance(20000);
    assert.equal(polled(), stopped);
});

test('show26 mods: the page lists Show 26 packs from data/mods', async () => {
    const view = open({ ...set_up, modsKnown: true, mods: true }, {
        'get-mods': {
            installed: true, supported: true, folder: 'Q:\\show26\\data\\mods',
            mods: [{ name: 'Cuba', enabled: true, files: 2, size: 2048, title: 'Cuba uniforms' }]
        }
    });
    await ready(view);
    view.id('mods').click();
    for (let i = 0; i < 6; i++) await view.clock.advance(0);
    const requested = view.requests.filter(item => item.command === 'get-mods').pop();
    assert.equal(requested.payload.game, 'show26');
    const panel = view.id('show26-mods-panel');
    assert.ok(view.document.querySelector('#show26-mods-panel'));
    assert.match(panel.innerHTML, /Cuba uniforms/);
});

test('show26 mods: the game-key and folder-entry refusals are shown in every language', async () => {
    const keys = ['mods.errors.gameRequired', 'mods.errors.gameMismatch', 'mods.errors.folderShow26',
        'mods.errors.gameShape'];
    const values = { pack: 'MLB The Show 23', tile: 'MLB The Show 26' };
    const view = open({ ...set_up, modsKnown: true, mods: true });
    await ready(view);
    const i18n = view.window.LauncherI18n;
    const english = {};
    for (const language of ['en', 'fr', 'es', 'ru']) {
        i18n.setLanguage(language);
        for (const key of keys) {
            const text = i18n.t(key, values);
            assert.notEqual(text, key, `${language} ${key}`);
            assert.ok(text.length > 20, `${language} ${key}`);
            if (key === 'mods.errors.gameMismatch') {
                assert.match(text, /MLB The Show 23/);
                assert.match(text, /MLB The Show 26/);
            }
            if (language === 'en') english[key] = text;
            else assert.notEqual(text, english[key], `${language} ${key} is English`);
        }
    }

    // A refused pack on the page shows the translated reason.
    const refused = open({ ...set_up, modsKnown: true, mods: true }, {
        'get-mods': {
            installed: true, supported: true, folder: 'Q:\\show26\\data\\mods',
            mods: [{
                name: 'Pack', enabled: false, files: 1, size: 10, error: 'This pack is for MLB The Show 23.',
                errorCode: 'gameMismatch', errorValues: values
            }]
        }
    });
    await ready(refused);
    refused.window.LauncherI18n.setLanguage('fr');
    refused.id('mods').click();
    for (let i = 0; i < 6; i++) await refused.clock.advance(0);
    const text = refused.id('show26-mods-panel').innerHTML;
    assert.match(text, /MLB The Show 23/);
    assert.match(text, /Ce jeu est MLB The Show 26/);
});
