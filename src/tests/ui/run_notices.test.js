const assert = require('node:assert/strict');
const { page, test } = require('./harness');

// The two start-up notices on the game page: a launcher opened "as administrator", and a data
// folder it cannot write to.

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

function open(settings = {}) {
    const requests = [];
    const replies = {
        'get-settings': { playerName: 'Player', language: 'en', offline: true, channel: 'stable',
            discordPresence: false, discordPresenceNotice: false, elevated: false, dataWritable: true,
            dataFolder: 'D:\\Launchers\\show-pc', ...settings },
        'get-launcher-update': { enabled: false },
        'get-games': [show23],
        'get-show23': ready,
        'get-play': { phase: 'idle', result: 'finished' },
        'save-setting': true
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
    return { ...view, requests, id };
}

test('administrator notice: shown when elevated, hidden otherwise, and dismissed for this run only', async () => {
    const elevated = open({ elevated: true });
    await elevated.clock.advance(0);
    assert.equal(elevated.id('administrator-notice').hidden, false);
    assert.match(elevated.id('administrator-notice').textContent, /running as administrator/);

    elevated.id('administrator-notice-dismiss').click();
    await elevated.clock.advance(0);
    assert.equal(elevated.id('administrator-notice').hidden, true);
    // Dismissing is for this run only: nothing is saved, so the next start says it again.
    assert.equal(elevated.requests.filter(row => row.command === 'save-setting').length, 0);
    const nextStart = open({ elevated: true });
    await nextStart.clock.advance(0);
    assert.equal(nextStart.id('administrator-notice').hidden, false);

    const normal = open({ elevated: false });
    await normal.clock.advance(0);
    assert.equal(normal.id('administrator-notice').hidden, true);
});

test('data folder notice: names the folder the launcher cannot write to, with no dismiss', async () => {
    const folder = 'D:\\Show PC\\show-pc';
    const blocked = open({ dataWritable: false, dataFolder: folder });
    await blocked.clock.advance(0);
    assert.equal(blocked.id('data-folder-notice').hidden, false);
    const text = blocked.id('data-folder-notice-text').textContent;
    assert.match(text, /can't write to D:\\Show PC\\show-pc/);
    assert.match(text, /Move the whole launcher folder/);
    assert.equal(blocked.id('data-folder-notice').querySelector('button'), null);

    const writable = open({ dataWritable: true });
    await writable.clock.advance(0);
    assert.equal(writable.id('data-folder-notice').hidden, true);
});

test('both notices read the same in French, Spanish and Russian', async () => {
    const view = open({ elevated: true, dataWritable: false, dataFolder: 'D:\\Show PC' });
    await view.clock.advance(0);
    const i18n = view.window.LauncherI18n;
    const english = { administrator: i18n.t('notice.administrator'), dataFolder: i18n.t('notice.dataFolder') };
    for (const language of ['fr', 'es', 'ru']) {
        i18n.setLanguage(language);
        for (const key of ['administrator', 'dataFolder']) {
            const text = i18n.t('notice.' + key);
            assert.notEqual(text, 'notice.' + key, `${language} ${key}`);
            assert.notEqual(text, english[key], `${language} ${key} is translated`);
            assert.equal(text.includes('{{folder}}'), key === 'dataFolder', `${language} ${key} keeps {{folder}}`);
        }
    }
    i18n.setLanguage('en');
    assert.match(i18n.t('notice.dataFolder', { folder: 'D:\\Show PC' }), /D:\\Show PC/);
});
