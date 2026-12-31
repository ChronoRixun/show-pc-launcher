const assert = require('node:assert/strict');
const { page, test } = require('./harness');

async function open(online) {
    const saves = [];
    const ready = { ready: true, setUp: true, version: '1.00' };
    const replies = {
        'get-settings': { language: 'en', channel: 'stable', playerName: '' },
        'get-launcher-update': { enabled: false },
        'get-games': [{ key: 'show23' }, {
            key: 'show24', displayName: 'MLB The Show 24', playableVersion: '1.00',
            commands: { status: 'get-show24', playStatus: 'get-show24-play' }
        }],
        'get-show23': { ...ready, online },
        'get-show24': { ...ready, online: { offered: true, enabled: false, connected: true } },
        'get-play': { phase: 'idle' },
        'get-show24-play': { phase: 'idle' }
    };
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/mods-view.js', 'app/launcher-update.js',
            'app/game-channel-view.js', 'app/main.js'],
        backend: { handle(command, payload) {
            if (command === 'set-show23-online' || command === 'set-show24-online') {
                saves.push([command, payload.enabled]);
                replies[command.replace('set-', 'get-').replace('-online', '')].online.enabled = payload.enabled;
                return true;
            }
            return replies[command] ?? null;
        } }
    });
    const id = name => view.document.getElementById(name);
    await view.clock.advance(0);
    id('show23').click();
    await view.clock.advance(0);
    return { ...view, id, saves };
}

test('show23 online: absent capability hides the switch', async () => {
    for (const online of [undefined, { offered: false }]) {
        const { id } = await open(online);
        assert.equal(id('online-panel').hidden, true);
        assert.equal(id('play').disabled, false);
    }
});

test('show23 online: default on, no name required, saves independently of Show 24', async () => {
    const { id, window, clock, saves } = await open({ offered: true, connected: true });
    const toggle = id('online-play');
    assert.equal(id('online-panel').hidden, false);
    assert.equal(toggle.checked, true);
    assert.equal(toggle.disabled, false);
    assert.equal(id('online-status').hidden, true);
    assert.equal(id('online-more-details').hidden, true);
    assert.match(id('online-help').textContent, /^Play online from the game’s own menus\.\n.*All mods must be off\.$/);
    toggle.checked = false;
    toggle.dispatchEvent(new window.Event('change', { bubbles: true }));
    await clock.advance(0);
    assert.deepEqual(saves, [['set-show23-online', false]]);
    assert.equal(toggle.checked, false);
    id('show24').click();
    await clock.advance(0);
    assert.equal(id('online-more-details').hidden, false);
    assert.match(id('online-help').textContent, /Diamond Dynasty/);
    toggle.checked = true;
    toggle.dispatchEvent(new window.Event('change', { bubbles: true }));
    await clock.advance(0);
    assert.deepEqual(saves[1], ['set-show24-online', true]);
    id('show23').click();
    await clock.advance(0);
    assert.equal(toggle.checked, false);
});

test('show23 online: disconnected keeps the saved setting and help follows the language', async () => {
    const { id, window } = await open({ offered: true, enabled: true, connected: false });
    assert.equal(id('online-play').checked, true);
    assert.match(id('online-status').textContent, /Offline mode/);
    const texts = new Set();
    for (const language of ['en', 'fr', 'es', 'ru']) {
        window.LauncherI18n.setLanguage(language);
        window.LauncherI18n.applyStaticTranslations();
        texts.add(id('online-help').textContent);
    }
    assert.equal(texts.size, 4);
});
