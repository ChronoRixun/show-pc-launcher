const assert = require('node:assert/strict');
const { page, test } = require('./harness');

// Values made inside the page compare by content.
const plain = value => JSON.parse(JSON.stringify(value));

const show23 = {
    key: 'show23', displayName: 'MLB The Show 23', titleId: 'CUSA35521', state: 'setUp',
    art: { card: 'show23-card.png', banner: 'show23-banner.png' },
    features: { cardImport: true, mods: true, unlockAllCards: true, removeCopy: true, versions: true, matchData: true },
    commands: {
        status: 'get-show23', setup: 'setup-show23', setupStatus: 'get-setup-inputs', cancelSetup: 'cancel-setup',
        play: 'play-show23', playStatus: 'get-play', stopPlay: 'stop-play', verify: 'verify-show23',
        verifyStatus: 'get-verify', repair: 'repair-runtime', changeRuntime: 'change-runtime', runtimeStatus: 'get-runtime-repair'
    }
};
const install = 'Q:\\Games\\Show 23 Install';
const imported = extra => ({
    imported: true, ready: true, dryRun: false, problem: '', detail: '', source: 'Q:\\Old\\show23-pc', install,
    runtime: '0.2.8', keys: [{ name: 'show23-install', action: 'copied' }, { name: 'show23-player-name', action: 'copied' },
        { name: 'launcher-language', action: 'same' }],
    channel: { name: 'beta', action: 'copied' }, unpacker: [], changed: true, recorded: true, time: '2026-11-28T12:00:00Z', ...extra
});

// A backend whose import takes `steps` status polls; `reply` is the finished import's report.
function open({ info = {}, reply = imported(), steps = 2, replies = {} } = {}) {
    const requests = [];
    const job = { busy: false, polls: 0, result: null };
    let settings = { playerName: 'Player', language: 'en', offline: true, channel: 'stable' };
    const backend = {
        'get-settings': () => settings,
        'get-launcher-update': { enabled: false },
        'get-games': [show23],
        'get-show23': { ready: false, setUp: false, folder: '' },
        'get-play': { phase: 'idle' },
        'browse-folder': 'Q:\\Picked',
        'get-import-show23-pc': () => {
            if (job.busy && ++job.polls >= steps) {
                job.busy = false;
                job.result = reply;
                if (!reply.problem) {
                    settings = { ...settings, playerName: 'Old Player' };
                    backend['get-show23'] = { ready: true, setUp: true, version: '1.00', folder: install };
                }
            }
            return { busy: job.busy, waiting: job.busy && job.polls === 0, requested: false, imported: false, pending: false,
                     source: 'Q:\\Old\\show23-pc', origin: 'portable', oldLauncher: false, result: job.result, ...info,
                     ...(job.result && info.pending ? { pending: !!job.result.problem, imported: !job.result.problem } : {}) };
        },
        'import-show23-pc': () => {
            job.busy = true;
            job.polls = 0;
            return { started: true };
        },
        ...replies
    };
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/mods-view.js', 'app/launcher-update.js',
                  'app/migration-view.js', 'app/main.js'],
        backend: { handle(command, payload) {
            requests.push({ command, payload });
            const answer = backend[command];
            return typeof answer === 'function' ? answer(payload, requests) : (answer ?? null);
        } }
    });
    const id = name => view.document.getElementById(name);
    const sent = command => requests.filter(item => item.command === command);
    return { ...view, id, sent, job };
}

test('migration: Settings shows the show23-pc folder found and imports it; the tile and settings are read again', async () => {
    const view = open();
    await view.clock.advance(0);
    view.id('settings').click();
    await view.clock.advance(0);
    assert.equal(view.id('settings-import').querySelector('.section-h').textContent, 'Import from show23-pc');
    assert.match(view.id('settings-import').textContent, /nothing in it is moved or changed/);
    assert.match(view.id('settings-import').textContent, /start show23-pc\.exe: both use the same install/);
    assert.match(view.id('settings-import').textContent, /after that, the older server in show23-pc cannot open your progress/);
    assert.equal(view.id('import-source').textContent, 'Found: Q:\\Old\\show23-pc');
    assert.equal(view.id('migration-card').hidden, true, 'no card without a request from show23-pc');
    assert.equal(view.sent('import-show23-pc').length, 0, 'nothing is imported unasked');

    view.id('import-show23-pc').click();
    await view.clock.advance(0);
    assert.deepEqual(plain(view.sent('import-show23-pc')[0].payload), {});
    assert.equal(view.id('import-result').textContent, 'Importing from show23-pc…');
    assert.equal(view.id('import-show23-pc').disabled, true);
    await view.clock.advance(1000);
    assert.equal(view.id('import-result').textContent,
        'Imported from show23-pc: 3 settings. MLB The Show 23 uses your install at Q:\\Games\\Show 23 Install, where it is.');
    assert.equal(view.id('import-show23-pc').disabled, false);
    assert.equal(view.id('player-name').value, 'Old Player', 'the settings are read again');
    assert.ok(view.sent('get-show23').length >= 2, 'the tile is read again');
    view.id('show23').click();
    await view.clock.advance(0);
    assert.equal(view.id('game-state').textContent, 'Ready');
});

test('migration: a request from show23-pc imports once on its own and the Home card says how it went', async () => {
    const view = open({ info: { requested: true, pending: true, source: 'Q:\\Old\\show23-pc', origin: 'request' }, steps: 3 });
    await view.clock.advance(0);
    assert.deepEqual(plain(view.sent('import-show23-pc').map(item => item.payload)), [{ automatic: true }]);
    assert.equal(view.id('migration-card').hidden, false);
    assert.match(view.id('migration-card-text').textContent, /show23-pc/);
    assert.equal(view.id('migration-card-dismiss').hidden, true, 'no dismiss while it runs');
    await view.clock.advance(2000);
    assert.match(view.id('migration-card-text').textContent, /^Imported from show23-pc: 3 settings\./);
    assert.match(view.id('migration-card').textContent, /both use the same install/);
    assert.equal(view.id('migration-card-retry').hidden, true);
    assert.equal(view.id('migration-card-dismiss').textContent, 'OK');
    assert.equal(view.id('game-state').textContent, 'Ready');
    view.id('migration-card-dismiss').click();
    assert.equal(view.id('migration-card').hidden, true);
    assert.equal(view.sent('import-show23-pc').length, 1, 'imported once');
});

test('migration: a refusal is explained, nothing is retried on its own, and another install needs a second choice', async () => {
    const view = open({ info: { requested: true, pending: true },
        reply: imported({ imported: false, ready: false, problem: 'otherInstall', detail: 'Q:\\Games\\Other', keys: [], changed: false, recorded: false }) });
    await view.clock.advance(2000);
    assert.equal(view.sent('import-show23-pc').length, 1);
    assert.match(view.id('migration-card-text').textContent, /already uses another MLB The Show 23 install \(Q:\\Games\\Other\)/);
    assert.equal(view.id('migration-card-replace').hidden, false);
    assert.equal(view.id('migration-card-retry').hidden, false);
    assert.equal(view.id('migration-card-dismiss').textContent, 'Dismiss');
    assert.equal(view.id('game-state').textContent, 'Not set up', 'the tile is unchanged');
    view.id('migration-card-replace').click();
    await view.clock.advance(0);
    assert.deepEqual(plain(view.sent('import-show23-pc')[1].payload), { automatic: true, replace: true });

    const running = open({ reply: imported({ imported: false, ready: false, problem: 'oldLauncher', keys: [] }) });
    await running.clock.advance(0);
    running.id('settings').click();
    running.id('import-show23-pc').click();
    await running.clock.advance(2000);
    assert.equal(running.id('import-result').textContent, 'The show23-pc launcher is running. Close it, then import again.');
    assert.equal(running.id('import-replace-row').hidden, true);

    const none = open({ info: { source: '' }, replies: { 'import-show23-pc': { started: false, blocked: 'source' } } });
    await none.clock.advance(0);
    assert.equal(none.id('import-show23-pc').disabled, true);
    assert.match(none.id('import-source').textContent, /^No show23-pc launcher was found/);
    none.id('import-show23-pc-pick').click();
    await none.clock.advance(0);
    assert.deepEqual(plain(none.sent('import-show23-pc')[0].payload), { folder: 'Q:\\Picked' });
    assert.match(none.id('import-result').textContent, /^No show23-pc launcher data was found there/);
});

test('migration: the panel names the folder and install found before Import, and an old 0.1 engine is refused plainly', async () => {
    const found = open({ info: { install: 'Q:\\Games\\Real Install' } });
    await found.clock.advance(0);
    found.id('settings').click();
    await found.clock.advance(0);
    assert.equal(found.id('import-source').textContent, 'Found: Q:\\Old\\show23-pc');
    assert.equal(found.id('import-install').hidden, false);
    assert.equal(found.id('import-install').textContent, 'Install: Q:\\Games\\Real Install');
    assert.equal(found.id('import-show23-pc').disabled, false);
    assert.equal(found.id('import-result').hidden, true, 'nothing to say before Import');
    assert.equal(found.id('import-pick-row').hidden, true);

    // The only show23-pc found names an install still on the 0.1 engine: said before Import, Import stays off.
    const old = open({ info: { source: 'Q:\\Profiles\\P\\AppData\\Local\\show23-pc', origin: 'local',
        install: 'Q:\\Old Test Install', problem: 'oldRuntime', detail: '0.1.0' } });
    await old.clock.advance(0);
    old.id('settings').click();
    await old.clock.advance(0);
    assert.equal(old.id('import-source').textContent, 'Found: Q:\\Profiles\\P\\AppData\\Local\\show23-pc');
    assert.equal(old.id('import-install').textContent, 'Install: Q:\\Old Test Install');
    assert.equal(old.id('import-result').textContent,
        'This install still has the old 0.1 engine. Open it in show23-pc and update it first, then import.');
    assert.equal(old.id('import-show23-pc').disabled, true);
    assert.equal(old.id('import-pick-row').hidden, false);
    assert.match(old.id('import-pick-row').textContent, /Not the show23-pc you play from\? Choose its folder\./);
    old.id('import-show23-pc-pick-again').click();
    await old.clock.advance(0);
    assert.deepEqual(plain(old.sent('import-show23-pc')[0].payload), { folder: 'Q:\\Picked' });
    await old.clock.advance(1000);
    assert.match(old.id('import-result').textContent, /^Imported from show23-pc: 3 settings\./);
    assert.equal(old.id('import-pick-row').hidden, true);
});

test('migration: a refusal names the show23-pc folder and install it used and offers Choose folder there', async () => {
    const verify = imported({ imported: false, ready: false, problem: 'runtimeVerify', source: 'Q:\\Old\\show23-pc',
        install: 'Q:\\Gutted Install', detail: '12 of 40 runtime files failed verification (first: Game engine / bb-probe.exe).',
        keys: [], changed: false, recorded: false });
    const view = open({ reply: verify });
    await view.clock.advance(0);
    view.id('settings').click();
    view.id('import-show23-pc').click();
    await view.clock.advance(2000);
    assert.equal(view.id('import-result').textContent,
        'The engine and server in the install did not verify (12 of 40 runtime files failed verification (first: Game engine / ' +
        'bb-probe.exe).). Nothing was changed or repaired. Use Repair runtime in show23-pc, then import again. ' +
        'show23-pc folder: Q:\\Old\\show23-pc. Install: Q:\\Gutted Install.');
    assert.equal(view.id('import-pick-row').hidden, false);

    // From the Home card (the import show23-pc asked for), the same naming and a Choose folder button.
    const card = open({ info: { requested: true, pending: true, origin: 'request' },
        reply: imported({ imported: false, ready: false, problem: 'oldRuntime', detail: '0.1.0', install: 'Q:\\Old Install',
            keys: [], changed: false, recorded: false }) });
    await card.clock.advance(2000);
    assert.equal(card.id('migration-card-text').textContent,
        'This install still has the old 0.1 engine. Open it in show23-pc and update it first, then import. ' +
        'show23-pc folder: Q:\\Old\\show23-pc. Install: Q:\\Old Install.');
    assert.equal(card.id('migration-card-pick').hidden, false);
    assert.equal(card.id('migration-card-retry').hidden, false);
    card.id('migration-card-pick').click();
    await card.clock.advance(0);
    assert.deepEqual(plain(card.sent('import-show23-pc').map(item => item.payload)), [{ automatic: true }, { folder: 'Q:\\Picked' }]);

    // Refusals that are not about the folder do not offer another one.
    const running = open({ reply: imported({ imported: false, ready: false, problem: 'oldLauncher', keys: [] }) });
    await running.clock.advance(0);
    running.id('settings').click();
    running.id('import-show23-pc').click();
    await running.clock.advance(2000);
    assert.equal(running.id('import-pick-row').hidden, true);
    assert.doesNotMatch(running.id('import-result').textContent, /show23-pc folder:/);
});

test('migration: Home says the show23-pc launcher is running and keeps Play closed', async () => {
    const view = open({ replies: { 'get-show23': { ready: true, setUp: true, version: '1.00', folder: install,
        sharedInstallBlock: 'oldLauncher' } } });
    await view.clock.advance(0);
    assert.equal(view.id('play').disabled, true);
    assert.match(view.id('game-source-notice').textContent, /^The show23-pc launcher is running and uses this install\./);
    const i18n = view.window.LauncherI18n;
    assert.match(i18n.t('play.oldLauncher'), /show23-pc/);
    assert.match(i18n.t('checks.oldLauncher'), /show23-pc/);
});

test('migration: every import string exists in every language', async () => {
    const view = open();
    await view.clock.advance(0);
    const i18n = view.window.LauncherI18n;
    const keys = [];
    const walk = (prefix, value) => {
        if (typeof value === 'string') keys.push(prefix);
        else for (const [key, inner] of Object.entries(value)) walk(prefix ? prefix + '.' + key : key, inner);
    };
    const english = ['title', 'help', 'rollback', 'sourceLabel', 'found', 'notFound', 'import', 'choose', 'replace', 'retry',
        'dismiss', 'ok', 'waiting', 'working', 'done', 'unchanged', 'install', 'where', 'whereFolder', 'pickOffer'];
    for (const key of english) walk('migration.' + key, 'x');
    for (const problem of ['oldLauncher', 'source', 'sameRoot', 'properties', 'noInstall', 'installNotReady', 'runtime',
        'oldRuntime', 'runtimeInUse', 'runtimeVerify', 'otherInstall', 'write', 'busy']) keys.push('migration.problem.' + problem);
    keys.push('migration.block.oldLauncher', 'migration.block.importing', 'checks.oldLauncher', 'cards.oldLauncher',
              'cards.importing', 'play.oldLauncher');
    i18n.setLanguage('en');
    const englishText = Object.fromEntries(keys.map(key => [key, i18n.t(key)]));
    for (const language of ['en', 'fr', 'es', 'ru']) {
        i18n.setLanguage(language);
        for (const key of keys) {
            assert.notEqual(i18n.t(key), key, `${language} ${key}`);
            if (language !== 'en' && !['migration.ok'].includes(key))
                assert.notEqual(i18n.t(key), englishText[key], `${language} ${key} is translated`);
        }
        assert.match(i18n.t('migration.found', { path: 'Q:\\X' }), /Q:\\X/, language);
        assert.match(i18n.t('migration.done', { path: 'Q:\\X', count: 4 }), /Q:\\X/, language);
        assert.match(i18n.t('migration.rollback'), /show23-pc\.exe/, language);
        assert.match(i18n.t('migration.install', { path: 'Q:\\I' }), /Q:\\I/, language);
        const where = i18n.t('migration.where', { source: 'Q:\\S', install: 'Q:\\I' });
        assert.ok(where.includes('Q:\\S') && where.includes('Q:\\I'), language);
        assert.match(i18n.t('migration.whereFolder', { source: 'Q:\\S' }), /Q:\\S/, language);
        assert.match(i18n.t('migration.problem.oldRuntime'), /0\.1/, language);
    }
});
