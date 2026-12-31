const assert = require('node:assert/strict');
const { page, test } = require('./harness');

// Payloads cross the vm context, so their objects come from another realm: compare their plain data.
const plain = value => JSON.parse(JSON.stringify(value));

const show23 = {
    key: 'show23', displayName: 'MLB The Show 23', titleId: 'CUSA35521', state: 'setUp',
    art: { card: 'show23-card.png', banner: 'show23-banner.png' },
    features: { cardImport: true, mods: true, unlockAllCards: true, removeCopy: true, versions: true, matchData: true },
    commands: {
        status: 'get-show23', setup: 'setup-show23', setupStatus: 'get-setup-inputs', cancelSetup: 'cancel-setup',
        play: 'play-show23', playStatus: 'get-play', stopPlay: 'stop-play', verify: 'verify-show23',
        verifyStatus: 'get-verify', repair: 'repair-show23-runtime', changeShow23Runtime: 'change-show23-runtime'
    }
};
const show24 = {
    key: 'show24', displayName: 'MLB The Show 24', titleId: 'CUSA43942', state: 'setUp',
    art: { card: 'show24-card.png', banner: 'show23-banner.png' },
    features: { runtimeChannel: true },
    commands: {
        status: 'get-show24', setup: 'setup-show24', setupStatus: 'get-show24-setup', cancelSetup: 'cancel-show24-setup',
        play: 'play-show24', playStatus: 'get-show24-play', stopPlay: 'stop-show24-play', verify: 'verify-show24',
        verifyStatus: 'get-show24-verify', repair: 'repair-show24-runtime', changeShow24Runtime: 'change-show24-runtime'
    }
};
const show20 = { ...show24, key: 'show20', displayName: 'MLB The Show 20', state: 'notSetUp',
    commands: { status: 'get-show20', setup: 'setup-show20', setupStatus: 'get-show20-setup',
        cancelSetup: 'cancel-show20-setup', play: 'play-show20', playStatus: 'get-show20-play',
        stopPlay: 'stop-show20-play', verify: 'verify-show20', verifyStatus: 'get-show20-verify',
        repair: 'repair-show20-runtime', changeRuntime: 'change-show20-runtime' } };

function open(replies = {}) {
    const requests = [];
    const backend = {
        'get-settings': { playerName: 'Player', language: 'en', offline: false, channel: 'stable' },
        'get-launcher-update': { enabled: false },
        'get-games': [show20, show23, show24],
        'get-show23': { ready: true, setUp: true, version: '1.00', folder: 'Q:\\Fixture\\Show23' },
        'get-show24': { ready: true, setUp: true, version: '1.00', folder: 'Q:\\Fixture\\Show24' },
        'get-show20': { ready: false, setUp: false, folder: '' },
        'get-play': { phase: 'idle' },
        'get-show24-play': { phase: 'idle' },
        'get-show20-play': { phase: 'idle' },
        'get-support-diagnostics': { text: 'show-pc launcher 1.9.1 (stable)\nMode: installed\n' },
        'get-game-channel': { game: 'show23', setting: '', channel: 'stable', installed: '0.2.9', bundled: '0.2.9',
            phase: 'idle', busy: false, latest: '', missing: 0, done: 0, total: 0, error: '', checkedAt: 0 },
        ...replies
    };
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/mods-view.js', 'app/launcher-update.js',
                  'app/game-channel-view.js', 'app/main.js'],
        backend: { handle(command, payload) {
            requests.push({ command, payload });
            const reply = backend[command];
            return typeof reply === 'function' ? reply(payload, requests) : (reply ?? null);
        } }
    });
    const id = name => view.document.getElementById(name);
    const sent = command => requests.filter(item => item.command === command);
    return { ...view, id, sent, backend };
}

async function supportPage(view) {
    await view.clock.advance(0);
    view.id('support').click();
    await view.clock.advance(0);
}

test('support diagnostics: every locale copies the same ordered game sections it displays', async () => {
    const row = (label, value) => ({ label, value });
    const status = (label, key, argument) => ({ label, valueKey: 'support.report.' + key, argument });
    const follow = (channel) => ({ ...status('gameChannel', 'follow'), argumentKey: 'updateChannel.' + channel });
    const names = ['20', '21', '22', '23', '24', '24 International Classic', '26'].map(suffix => 'MLB The Show ' + suffix);
    const sections = [
        { title: 'show-pc launcher 1.9.1', channel: 'beta', rows: [status('offline', 'yes')] },
        ...names.map(title => ({ title, rows: [] }))
    ];
    sections[1].rows = [status('setup', 'notSetUp'), follow('beta'), status('engine', 'notInstalled')];
    sections[2].rows = [status('setup', 'setupMissing'), status('server', 'notInstalled')];
    sections[3].rows = [status('setup', 'notSetUp')];
    sections[4].rows = [status('setup', 'setUp'), { label: 'gameChannel', valueKey: 'updateChannel.stable' },
        row('engine', '0.2.9-beta.1'), status('server', 'notInstalled'), row('profile', '0.2.8')];
    sections[5].rows = [row('engine', '0.1.2'), status('eventsRule', 'presentBytes', '12')];
    sections[6].rows = [row('engine', '0.3.4'), status('pack', 'packRefused')];
    sections[7].rows = [status('setup', 'setUp'), follow('beta'), status('package', 'pendingTrial', '0.4.0')];

    const expected = {
        en: ['Game channel: Follows launcher (Beta)', 'Game channel: Stable', 'Game engine: Not installed',
            'Setup: Missing or invalid', 'Selected package: 0.4.0 (pending trial)'],
        fr: ['Canal du jeu: Même canal que le lanceur (Bêta)', 'Canal du jeu: Stable', 'Moteur du jeu: Non installé',
            'Configuration: Manquante ou invalide', 'Paquet sélectionné: 0.4.0 (essai en attente)'],
        es: ['Canal del juego: Mismo canal que el iniciador (Beta)', 'Canal del juego: Estable', 'Motor del juego: Sin instalar',
            'Configuración: Falta o no es válida', 'Paquete seleccionado: 0.4.0 (prueba pendiente)'],
        ru: ['Канал игры: Как у лаунчера (Бета)', 'Канал игры: Стабильный', 'Игровой движок: Не установлено',
            'Настройка: Отсутствует или повреждена', 'Выбранный пакет: 0.4.0 (ожидает пробного запуска)']
    };
    for (const [language, localized] of Object.entries(expected)) {
        const view = open({
            'get-settings': { language, offline: true, channel: 'beta' },
            'get-support-diagnostics': { text: 'Fallback only', sections, privatePath: 'Q:\\Fixture\\PrivatePlayer' },
            'copy-to-clipboard': { success: true }
        });
        await supportPage(view);
        const lines = Array.from(view.id('diagnostics').children, node => node.textContent.trim());
        assert.deepEqual(lines.filter(line => line.startsWith('MLB The Show ')), names);
        for (const line of localized) assert.ok(lines.includes(line), `${language}: ${line}`);
        assert.ok(lines.some(line => line.endsWith('0.2.9-beta.1')));
        assert.ok(lines.some(line => line.endsWith('0.1.2')));
        assert.ok(lines.some(line => line.endsWith('0.3.4')));
        const visible = lines.join('\n') + '\n';
        assert.doesNotMatch(visible, /PrivatePlayer|Fallback only|support\.report\./);
        view.id('copy-diagnostics').click();
        await view.clock.advance(0);
        assert.equal(view.sent('copy-to-clipboard').at(-1).payload.text, visible);
    }
});

test('support diagnostics: a text-only reply still displays and copies the original text', async () => {
    const text = 'show-pc launcher 1.9.1 (stable)\nMode: installed\n';
    const view = open({ 'get-support-diagnostics': { text } });
    await supportPage(view);
    assert.deepEqual(Array.from(view.id('diagnostics').children, node => node.textContent), text.trimEnd().split('\n'));
    view.id('copy-diagnostics').click();
    await view.clock.advance(0);
    assert.equal(view.sent('copy-to-clipboard').at(-1).payload.text, text);
});

test('support logs: lists all games, saves with a busy state, then shows the file', async () => {
    let release;
    const saving = new Promise(resolve => { release = resolve; });
    const view = open({ 'save-support-logs': () => saving });
    await supportPage(view);

    const select = view.id('support-logs-game');
    assert.deepEqual(select.options.map(option => option.value), ['show20', 'show23', 'show24']);
    assert.deepEqual(select.options.map(option => option.textContent), ['MLB The Show 20', 'MLB The Show 23', 'MLB The Show 24']);
    assert.equal(select.value, 'show23', 'the selected tile is the default');
    assert.equal(view.id('support-show-log').hidden, true);

    view.id('save-logs').click();
    assert.equal(view.id('save-logs').disabled, true);
    assert.equal(view.id('save-logs-label').textContent, 'Saving logs…');
    assert.equal(view.id('support-logs-status').textContent, 'Saving logs…');
    await view.clock.advance(0);
    assert.deepEqual(plain(view.sent('save-support-logs').at(-1).payload), { game: 'show23' });

    release({ success: true, name: 'show-pc-logs-show23-20261210-180531.zip', folder: 'downloads',
        path: 'Q:\\Fixture\\Downloads\\show-pc-logs-show23-20261210-180531.zip', bytes: 1024,
        files: ['engine-20261210-180531-1-1.log'], trimmed: [] });
    await view.clock.advance(0);

    assert.equal(view.id('save-logs').disabled, false);
    assert.equal(view.id('save-logs-label').textContent, 'Save logs');
    assert.equal(view.id('support-logs-status').textContent,
        'Saved show-pc-logs-show23-20261210-180531.zip to Downloads.');
    assert.equal(view.id('support-show-log').hidden, false);
    view.id('support-show-log').click();
    await view.clock.advance(0);
    assert.equal(view.sent('open-support-log').at(-1).payload.path,
        'Q:\\Fixture\\Downloads\\show-pc-logs-show23-20261210-180531.zip');
});

test('support logs: a failed setup offers Support and becomes the default with no games set up', async () => {
    const view = open({
        'get-games': [show20, { ...show23, state: 'notSetUp' }, { ...show24, state: 'notSetUp' }],
        'get-show23': { setUp: false }, 'get-show24': { setUp: false },
        'browse-folder': 'Q:\\Fixture\\Folder',
        'setup-show20': { stages: { check: { state: 'failed', findings: [
            { id: 'base.metadata', state: 'failed', values: { reason: 'invalid' } }
        ] } } }
    });
    await supportPage(view);
    assert.equal(view.id('support-logs-game').value, 'show23');
    view.id('show20').click();
    view.id('setup-open').click();
    assert.equal(view.id('setup-continue').disabled, true);
    assert.equal(view.id('setup-progress').hidden, true);
    assert.equal(view.id('setup-save-logs').hidden, true);
    view.id('base-choose').click();
    await view.clock.advance(0);
    view.id('install-folder').click();
    await view.clock.advance(0);
    view.id('setup-continue').click();
    await view.clock.advance(0);
    const hint = view.id('setup-save-logs');
    assert.ok(hint && !hint.hidden, 'the failed setup offers a Support button');
    hint.click();
    await view.clock.advance(0);
    assert.equal(view.id('support-page').hidden, false);
    view.id('show24').click();
    view.id('support').click();
    await view.clock.advance(0);
    view.id('save-logs').click();
    await view.clock.advance(0);
    assert.deepEqual(plain(view.sent('save-support-logs').at(-1).payload), { game: 'show20' });
});

test('support logs: an error answer and an exception both show a translated line', async () => {
    const view = open({ 'save-support-logs': { success: false, code: 'no-logs', error: 'No log files were found.' } });
    await supportPage(view);
    view.id('save-logs').click();
    await view.clock.advance(0);
    assert.equal(view.id('support-logs-status').textContent, 'No logs were found for this game yet.');
    assert.equal(view.id('support-show-log').hidden, true);

    view.backend['save-support-logs'] = () => { throw new Error('fixture failure'); };
    view.id('save-logs').click();
    await view.clock.advance(0);
    assert.equal(view.id('support-logs-status').textContent, 'Could not save the logs. Try again.');
});

test('support logs: the game selected in the sidebar is chosen when the page opens', async () => {
    const view = open();
    await view.clock.advance(0);
    view.id('show24').click();
    await view.clock.advance(0);
    view.id('support').click();
    await view.clock.advance(0);
    assert.equal(view.id('support-logs-game').value, 'show24');
});

test('support logs: the graphics list follows the selected game and appears in Review', async () => {
    const show26 = { ...show24, key: 'show26', displayName: 'MLB The Show 26' };
    const file = { name: 'graphics/fixture.kpm', bytes: 128 };
    const view = open({
        'get-games': [show23, show26],
        'save-support-logs': { success: true, plan: true, totalBytes: file.bytes, files: [file] }
    });
    await supportPage(view);
    const note = view.id('support-graphics-list');
    const select = view.id('support-logs-game');
    assert.equal(note.hidden, true);
    view.id('save-logs-choose').click();
    select.value = 'show26';
    select.dispatchEvent(new view.window.Event('change'));
    assert.equal(note.hidden, false);
    assert.equal(note.textContent, 'For MLB The Show 26, the ZIP also includes a small list of the graphics your game has prepared. It helps us prepare them in advance for everyone. The list contains no names, folders or game code.');
    view.id('save-logs-review').click();
    await view.clock.advance(0);
    assert.deepEqual(plain(view.sent('save-support-logs').at(-1).payload), { game: 'show26', plan: true });
    assert.equal(view.id('save-logs-plan-list').children[0].children[0].textContent, file.name);
    select.value = 'show23';
    select.dispatchEvent(new view.window.Event('change'));
    assert.equal(note.hidden, true);
    assert.equal(view.id('save-logs-plan').hidden, true);
});

test('support logs: every new string exists in English, French, Spanish and Russian', async () => {
    const view = open();
    await supportPage(view);
    const i18n = view.window.LauncherI18n;
    const keys = ['saveLogs', 'saveLogsHelp', 'graphicsList', 'setupSaveLogs', 'logsGame', 'saveLogsButton', 'savingLogs', 'savedLogs',
                  'showLogFile', 'downloads', 'desktop', 'logsNoGames', 'chooseLogs', 'includeLauncher',
                  'includeAlways', 'includeRuns', 'includeRunsHelp', 'includeSettings',
                  'includeSettingsHelp', 'reviewLogs', 'checkingLogs', 'planTitle', 'planTotal', 'planNote',
                  'planSave', 'planCancel', 'planError'];
    const errors = ['not-set-up', 'no-logs', 'write-failed', 'too-large', 'unsupported-game', 'no-folder', 'generic'];
    for (const language of ['en', 'fr', 'es', 'ru']) {
        i18n.setLanguage(language);
        for (const key of keys) assert.notEqual(i18n.t('support.' + key), 'support.' + key, `${language} ${key}`);
        for (const key of errors) {
            assert.notEqual(i18n.t('support.logsError.' + key), 'support.logsError.' + key, `${language} ${key}`);
        }
    }
});

test('support logs: the panel reviews the chosen files, then saves them', async () => {
    const plan = { success: true, plan: true, totalBytes: 2112,
        files: [{ name: 'logs/engine-20261210-180531-1-1.log', bytes: 2048 },
                { name: 'settings/bbport.ini', bytes: 64 }] };
    const view = open({
        'save-support-logs': payload => payload.plan ? plan
            : { success: true, name: 'show-pc-logs-show23-20261210-180531.zip', folder: 'downloads',
                path: 'Q:\\Fixture\\Downloads\\show-pc-logs-show23-20261210-180531.zip', bytes: 1024,
                files: [], trimmed: [] }
    });
    await supportPage(view);

    assert.equal(view.id('save-logs-options').hidden, true);
    view.id('save-logs-choose').click();
    assert.equal(view.id('save-logs-options').hidden, false);
    assert.equal(view.id('save-logs-choose').getAttribute('aria-expanded'), 'true');
    assert.equal(view.id('support-logs-launcher').checked, true);
    assert.equal(view.id('support-logs-launcher').disabled, true);
    assert.equal(view.id('support-logs-runs').checked, true);

    view.id('support-logs-settings').checked = true;
    view.id('save-logs-review').click();
    await view.clock.advance(0);

    assert.deepEqual(plain(view.sent('save-support-logs').at(-1).payload),
        { game: 'show23', settings: true, plan: true });
    assert.equal(view.id('save-logs-plan').hidden, false);
    const rows = view.id('save-logs-plan-list').children;
    assert.equal(rows.length, 2);
    assert.deepEqual(Array.from(rows[0].children, span => span.textContent), ['logs/engine-20261210-180531-1-1.log', '2.0 KiB']);
    assert.deepEqual(Array.from(rows[1].children, span => span.textContent), ['settings/bbport.ini', '64 B']);
    assert.equal(view.id('save-logs-plan-total').textContent, 'Total: 2.1 KiB');

    view.id('save-logs-plan-save').click();
    await view.clock.advance(0);
    assert.deepEqual(plain(view.sent('save-support-logs').at(-1).payload),
        { game: 'show23', settings: true });
    assert.equal(view.id('save-logs-plan').hidden, true);
    assert.equal(view.id('support-logs-status').textContent,
        'Saved show-pc-logs-show23-20261210-180531.zip to Downloads.');

    // Cancel drops the review list without saving anything more.
    const saves = view.sent('save-support-logs').length;
    view.id('save-logs-review').click();
    await view.clock.advance(0);
    assert.equal(view.id('save-logs-plan').hidden, false);
    view.id('save-logs-plan-cancel').click();
    assert.equal(view.id('save-logs-plan').hidden, true);
    assert.equal(view.id('save-logs-plan-list').children.length, 0);
    assert.equal(view.sent('save-support-logs').length, saves + 1);
});

test('support logs: a failed review shows the translated error and no list', async () => {
    const view = open({ 'save-support-logs': { success: false, code: 'no-logs', error: 'No logs.' } });
    await supportPage(view);
    view.id('save-logs-choose').click();
    view.id('save-logs-review').click();
    await view.clock.advance(0);
    assert.equal(view.id('save-logs-plan').hidden, true);
    assert.equal(view.id('support-logs-status').textContent, 'No logs were found for this game yet.');
});

