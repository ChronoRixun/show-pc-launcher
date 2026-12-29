const assert = require('node:assert/strict');
const { page, test } = require('./harness');

const stage = (state, findings = []) => ({ state, findings });
const finding = (id, state, values = {}) => ({ id, state, values });
const setupResult = stages => ({ busy: false, stages });

function open(overrides = {}, scripts = []) {
    const requests = [];
    const setup = {
        'get-settings': { playerName: 'Player', language: 'en', theme: 'default', offline: true, channel: 'stable' },
        'get-show23': { ready: false, folder: '' },
        'get-launcher-update': { enabled: false },
        'browse-folder': 'Q:\\Fixture\\Destination',
        'browse-file': 'Q:\\Fixture\\Source.pkg',
        'setup-show23': { busy: true },
        'get-setup-inputs': setupResult({ check: stage('failed', [finding('base.complete', 'failed', { reason: 'truncated' })]) }),
        ...overrides
    };
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/mods-view.js', 'app/launcher-update.js', ...scripts, 'app/main.js'],
        backend: { handle(command, payload) {
            requests.push({ command, payload });
            const reply = setup[command];
            return typeof reply === 'function' ? reply(requests, payload) : (reply ?? null);
        } }
    });
    return { ...view, requests, id: name => view.document.getElementById(name) };
}

test('show23: setup captures the chosen inputs and stops before enabling Play', async () => {
    const view = open();
    await view.clock.advance(0);
    const id = view.id;
    assert.equal(id('game-state').textContent, 'Not set up');
    assert.equal(id('play').disabled, true);
    id('setup-open').click();
    assert.equal(id('setup').hidden, false);
    assert.equal(id('setup-continue').disabled, true);
    assert.equal(id('base-folder').getAttribute('aria-checked'), 'true');
    id('base-package').click();
    id('base-choose').click();
    id('install-folder').click();
    await view.clock.advance(0);
    assert.equal(id('setup-continue').disabled, false);
    id('setup-continue').click();
    await view.clock.advance(0);
    const call = view.requests.find(item => item.command === 'setup-show23');
    assert.equal(call.payload.kind, 'package');
    assert.equal(call.payload.base, 'Q:\\Fixture\\Source.pkg');
    assert.equal(call.payload.update, '');
    assert.equal(call.payload.install, 'Q:\\Fixture\\Destination');
    assert.match(id('setup-status').textContent, /incomplete|still downloading/i);
    assert.equal(id('setup-title').textContent, 'Set up stopped');
    assert.equal(id('setup-stages').querySelector('[data-stage="check"]').classList.contains('failed'), true);
    assert.equal(id('setup-stages').querySelectorAll('.todo').length, 4);
    assert.equal(id('setup-alert').hidden, false);
    assert.equal(view.document.activeElement, id('setup-retry'));
    assert.equal(id('play').disabled, true);
});

test('show23: the offline setting suppresses startup update checks', async () => {
    const view = open({ 'get-launcher-update': { enabled: true, state: 'idle' } });
    await view.clock.advance(0);
    assert.equal(view.id('check-parts').disabled, true);
    assert.equal(view.requests.some(item => item.command === 'check-launcher-update'), false);
});

test('show23: Ready comes from the native install state', async () => {
    const view = open({ 'get-show23': { ready: true, folder: 'Q:\\Fixture\\Destination' } });
    await view.clock.advance(0);
    assert.equal(view.id('game-state').textContent, 'Ready');
    assert.equal(view.id('play').disabled, false);
});

test('show23: a fresh profile explains the first launch and labels the engine and server', async () => {
    const view = open({
        'get-show23': { ready: true, firstStart: true },
        'get-parts': { parts: [{ part: 'emulator', version: '2.0.0' }] }
    });
    await view.clock.advance(0);
    assert.match(view.id('game-source-notice').textContent, /first launch can take a few minutes/i);
    assert.equal(view.id('scorebug-runtime-label').textContent, 'Engine and server');
    assert.equal(view.id('scorebug-runtime').textContent, '2.0.0');
});

test('show23: Settings shows the combined runtime version and the unpublished launcher release', async () => {
    const view = open({
        'get-settings': { language: 'en', theme: 'default', offline: false, channel: 'stable' },
        'get-launcher-update': { enabled: false, state: 'check-failed', error: 'No release has been published yet.' },
        'get-parts': { busy: false, parts: [
            { part: 'launcher', version: '0.1.0' },
            { part: 'emulator', version: '1.2.3-beta.1', prerelease: true },
            { part: 'server', version: '2.0.0' },
            { part: 'profile', version: '' }
        ] }
    }, ['app/game-channel-view.js']);
    await view.clock.advance(0);
    view.id('settings').click();
    await view.clock.advance(0);
    assert.equal(view.id('settings-launcher').querySelector('table'), null);
    assert.equal(view.id('launcher-installed-version').textContent, 'Launcher version 0.1.0');
    assert.equal(view.id('part-status-launcher').textContent, 'No release published yet');
    assert.equal(view.id('game-channel-version-show23').textContent, 'Engine and server 1.2.3-beta.1 / 2.0.0');
});

test('night game: Home highlights Set up and disables the large Play button', async () => {
    const view = open();
    await view.clock.advance(0);
    const id = view.id;
    assert.equal(id('home-hero').querySelectorAll('.btn-primary.btn-lg').length, 1);
    assert.equal(id('setup-open').classList.contains('btn-primary'), true);
    assert.equal(id('play').disabled, true);
    assert.equal(id('play').classList.contains('btn-lg'), true);
    assert.equal(id('home-before').hidden, false);
    assert.equal(id('scorebug').hidden, false);
});

test('night game: Ready shows the game, engine and server versions from the native bridge', async () => {
    const parts = [
        { part: 'launcher', version: '2.5.6' },
        { part: 'emulator', version: '3.4.9-beta.2', prerelease: true },
        { part: 'server', version: '4.2.8' },
        { part: 'profile', version: '7.3.5' }
    ];
    const view = open({
        'get-settings': { channel: 'beta', offline: true, language: 'en' },
        'get-show23': { ready: true, version: '1.18', folder: 'Q:\\Fixture\\Game', updated: true },
        'get-parts': { parts }
    });
    await view.clock.advance(0);
    assert.equal(view.id('scorebug').hidden, false);
    assert.equal(view.id('scorebug-game').textContent, '1.18');
    assert.equal(view.id('scorebug-runtime').textContent, '3.4.9-beta.2 / 4.2.8');
    assert.equal(view.id('scorebug-status').textContent, 'Ready');
    assert.match(view.id('footer-version').textContent, /2\.5\.6/);
    assert.match(view.id('footer-channel').textContent, /Beta/);
});

test('night game: Set up replaces Home and its breadcrumb returns', async () => {
    const view = open();
    await view.clock.advance(0);
    const nav = view.window.FocusNav;
    nav.sync();
    view.id('setup-open').click();
    nav.sync();
    assert.equal(view.id('setup').hidden, false);
    assert.equal(view.id('home-hero').hidden, true);
    view.id('setup-back').click();
    assert.equal(view.id('setup').hidden, true);
    assert.equal(view.id('home-hero').hidden, false);
    assert.equal(view.document.activeElement, view.id('setup-open'));
    nav.sync();
    nav.press('Escape');
    assert.equal(view.id('setup').hidden, true, 'Back does not reopen the sub-view');
});

test('night game: the Settings channel radiogroup saves Beta', async () => {
    const view = open({
        'get-settings': (requests) => ({
            language: 'en', offline: true,
            channel: requests.some(row => row.command === 'save-setting') ? 'beta' : 'stable'
        }),
        'save-setting': true
    });
    await view.clock.advance(0);
    view.id('settings').click();
    await view.clock.advance(0);
    assert.equal(view.id('channel').getAttribute('role'), 'radiogroup');
    const beta = view.id('channel-beta');
    view.id('channel-stable').focus();
    view.window.FocusNav.press('ArrowRight', 'pad');
    await view.clock.advance(0);
    assert.equal(view.document.activeElement, beta);
    assert.equal(beta.getAttribute('aria-checked'), 'true');
    const save = view.requests.find(row => row.command === 'save-setting');
    assert.equal(save.payload.key, 'channel');
    assert.equal(save.payload.value, 'beta');
});

test('night game: an available empty Mods folder shows its three actions', async () => {
    const view = open({ 'get-mods': { installed: true, folder: 'Q:\\Fixture\\mods', mods: [] } });
    await view.clock.advance(0);
    view.id('mods').click();
    await view.clock.advance(0);
    assert.equal(view.id('home-hero').hidden, true);
    assert.equal(view.id('mods-panel').hidden, false);
    const empty = view.id('show23-mods-panel').querySelector('.empty');
    assert.equal(empty.querySelector('h2').textContent, 'No mods yet');
    assert.equal(empty.querySelectorAll('button').length, 3);
});

async function submitChecklist(view) {
    await view.clock.advance(0);
    view.id('setup-open').click();
    view.id('base-choose').click();
    view.id('install-folder').click();
    await view.clock.advance(0);
    view.id('setup-continue').click();
    await view.clock.advance(0);
}

test('setup: a base package with no unpacker stops after listing the input findings', async () => {
    const view = open({ 'get-setup-inputs': setupResult({
        check: stage('done', [
            finding('base.version', 'passed', { version: '1.00' }),
            finding('base.executable', 'later'), finding('update.offline', 'notice')
        ]),
        unpack: stage('stopped', [finding('unpack.noProgram', 'later')])
    }) });
    await submitChecklist(view);
    assert.equal(view.id('setup-stages').querySelector('[data-stage="check"]').classList.contains('done'), true);
    assert.equal(view.id('setup-stages').querySelector('[data-stage="unpack"]').classList.contains('stopped'), true);
    assert.match(view.id('setup-status').textContent, /no unpacker.*unpacked folder/i);
    assert.equal(view.id('setup-findings').children.length, 3);
    assert.match(view.id('setup-findings').textContent, /1\.00/);
    assert.equal(view.id('setup-retry').hidden, true);
    assert.equal(view.document.activeElement, view.id('setup-edit'));
});

test('setup: a package update with a folder base stops at Unpack', async () => {
    const view = open({ 'get-setup-inputs': setupResult({
        check: stage('done'), unpack: stage('stopped', [finding('unpack.mixed', 'later')])
    }) });
    await submitChecklist(view);
    assert.match(view.id('setup-status').textContent, /packages for both.*unpacked folders for both/i);
    assert.equal(view.id('setup-edit').hidden, false);
    assert.equal(view.id('setup-retry').hidden, true);
});

test('setup: an unpacked folder skips Unpack and successful Verify lists the findings', async () => {
    const view = open({ 'get-setup-inputs': setupResult({
        check: stage('done'), unpack: stage('not_needed', [finding('unpack.inPlace', 'passed')]),
        verify: stage('done', [finding('verify.directory', 'passed', { part: 'base', name: 'PS4', actual: 4 })]),
        settings: stage('done', [finding('settings.written', 'passed')]), finish: stage('done', [finding('finish.ready', 'passed')])
    }) });
    await submitChecklist(view);
    const unpack = view.id('setup-stages').querySelector('[data-stage="unpack"]');
    assert.equal(unpack.classList.contains('not-needed'), true);
    assert.match(unpack.querySelector('.stage-sub').textContent, /Not needed.*Using your unpacked folder where it is/);
    assert.equal(view.id('setup-verification').hidden, false);
    assert.match(view.id('setup-verify-findings').textContent, /PS4 sizes match the reference/);
    assert.match(view.id('setup-stages').querySelector('[data-stage="settings"] .stage-sub').textContent, /game record was written/);
    assert.equal(view.id('setup-alert').hidden, true);
    assert.equal(view.document.activeElement, view.id('setup-done'));
});

test('setup: Verify failure names the short directory and displays notice findings', async () => {
    const view = open({ 'get-setup-inputs': setupResult({
        check: stage('done'), unpack: stage('not_needed', [finding('unpack.inPlace', 'passed')]),
        verify: stage('failed', [
            finding('verify.directory', 'failed', { part: 'base', name: 'PS4', difference: 5 }),
            finding('verify.moduleDigest', 'notice', { part: 'update', name: 'libc.prx' })
        ])
    }) });
    await submitChecklist(view);
    assert.match(view.id('setup-status').textContent, /PS4 is incomplete \(5 B missing\)/);
    assert.match(view.id('setup-verify-findings').textContent, /checksum of libc\.prx differs/);
    assert.equal(view.id('setup-stages').querySelector('[data-stage="settings"]').classList.contains('todo'), true);
    assert.equal(view.id('setup-retry').hidden, false);
});

test('check inputs: a failed finding is the headline and Unpack never starts', async () => {
    const view = open({ 'get-setup-inputs': setupResult({ check: stage('failed', [
        finding('base.complete', 'failed', { reason: 'truncated' }), finding('install.local', 'passed')
    ]) }) });
    await submitChecklist(view);
    assert.equal(view.id('setup-stages').querySelector('[data-stage="check"]').classList.contains('failed'), true);
    assert.equal(view.id('setup-stages').querySelector('[data-stage="unpack"]').classList.contains('todo'), true);
    assert.match(view.id('setup-status').textContent, /incomplete|still downloading/i);
    assert.equal(view.id('setup-findings').children.length, 2);
    assert.equal(view.document.activeElement, view.id('setup-retry'));
});

test('check inputs: a folder without game metadata says what to pick and suggests the game folder', async () => {
    const view = open({ 'get-setup-inputs': setupResult({ check: stage('failed', [
        finding('base.metadata', 'failed', { reason: 'folderMissing', suggest: 'D:\\Games\\CUSA00000-app' }),
        finding('update.metadata', 'failed', { reason: 'folderMissing' })
    ]) }) });
    await submitChecklist(view);
    const text = view.id('setup-findings').textContent;
    assert.match(text, /Base game: no sce_sys\\param\.sfo in the selected folder\. Pick the game's top folder, the one that contains eboot\.bin and sce_sys\. Try this folder: D:\\Games\\CUSA00000-app/);
    assert.match(text, /Update: no sce_sys\\param\.sfo in the selected folder\./);
    assert.equal((text.match(/Try this folder/g) || []).length, 1);
});

test('setup: polling switches the running stage from Check inputs to Verify', async () => {
    let reply = { busy: true };
    const view = open({ 'get-setup-inputs': () => reply });
    await submitChecklist(view);
    assert.equal(view.id('setup-stages').querySelector('[data-stage="check"]').classList.contains('current'), true);
    assert.equal(view.id('setup-pending').hidden, false);
    assert.equal(view.id('setup-checklist').hidden, true);
    reply = { busy: true, stages: {
        check: stage('done', [finding('install.space', 'passed', { kind: 'in_place', needed: 2 ** 31, available: 2 ** 34, drive: 'Q:' })]),
        unpack: stage('not_needed', [finding('unpack.inPlace', 'passed')]), verify: stage('running')
    } };
    await view.clock.advance(160);
    assert.equal(view.id('setup-stages').querySelector('[data-stage="verify"]').classList.contains('current'), true);
    assert.match(view.id('setup-findings').textContent, /game stays where it is.*2 GiB.*16 GiB/);
    reply = setupResult({ ...reply.stages, verify: stage('done'), settings: stage('done'), finish: stage('done') });
    await view.clock.advance(160);
    assert.equal(view.id('setup-pending').hidden, true);
});

test('show23: Game set up with no runtime shows the saved version and Set up again in the overflow', async () => {
    const view = open({ 'get-show23': { ready: false, setUp: true, version: '1.21', updated: true } });
    await view.clock.advance(0);
    assert.equal(view.id('game-state').textContent, 'Game set up');
    assert.match(view.id('game-meta').textContent, /1\.21/);
    assert.match(view.id('game-source-notice').textContent, /game engine and local server are unavailable/i);
    assert.equal(view.id('setup-open').hidden, true);
    assert.equal(view.id('setup-again').textContent, 'Set up again');
    assert.equal(view.id('game-more-menu').contains(view.id('setup-again')), true);
    assert.equal(view.id('play').disabled, true);
});

test('show23: missing recorded game folder shows its path and primary Set up', async () => {
    const sourcePath = 'Q:\\Fixture\\Missing';
    const view = open({ 'get-show23': { ready: false, gameMissing: true, sourcePath } });
    await view.clock.advance(0);
    assert.equal(view.id('game-state').textContent, 'Game folder not found');
    assert.ok(view.id('game-source-notice').textContent.includes(sourcePath));
    assert.equal(view.id('setup-open').textContent, 'Set up');
    assert.equal(view.id('setup-open').classList.contains('btn-primary'), true);
    assert.equal(view.id('play').disabled, true);
});

test('show23: Verify Files displays game findings alongside the runtime message', async () => {
    const view = open({
        'get-show23': { ready: false, setUp: true, version: '1.00' },
        'verify-show23': true,
        'get-verify': { busy: false, message: 'No active runtime to verify.', findings: [
            finding('verify.executable', 'passed', { part: 'base' }),
            finding('verify.directory', 'notice', { part: 'base', name: 'FRONTEND', difference: 8 })
        ] }
    });
    await view.clock.advance(0);
    view.id('verify').click();
    await view.clock.advance(0);
    assert.equal(view.id('game-verification').hidden, false);
    assert.match(view.id('game-status').textContent, /No active runtime/);
    assert.match(view.id('game-verify-findings').textContent, /executable checksum matches/);
    assert.match(view.id('game-verify-findings').textContent, /FRONTEND has extra files/);
});

test('package source exposes the unpacker picker, folder source hides it', async () => {
    const view = open();
    await view.clock.advance(0);
    view.id('setup-open').click();
    assert.equal(view.id('setup-unpacker').hidden, true);
    view.id('base-package').click();
    assert.equal(view.id('setup-unpacker').hidden, false);
    view.id('base-folder').click();
    assert.equal(view.id('setup-unpacker').hidden, true);
});

test('package setup displays real byte progress and cancellation retains the selections', async () => {
    let canceled = false;
    const view = open({
        'get-setup-inputs': () => ({
            busy: !canceled, canceled, canCancel: !canceled,
            unpackProgress: { elapsed: 4, written: 45, expected: 100 },
            stages: { check: stage('done'), unpack: stage(canceled ? 'stopped' : 'running') }
        }),
        'cancel-setup': () => { canceled = true; return true; }
    });
    await submitChecklist(view);
    assert.match(view.id('unpack-progress').textContent, /4.*45 B.*100 B/);
    const base = view.id('base-path').value;
    view.id('cancel-unpack').click();
    await view.clock.advance(160);
    assert.equal(view.id('setup-picker').hidden, false);
    assert.equal(view.id('base-path').value, base);
});

test('installed copy offers removal only after confirmation', async () => {
    const view = open({ 'get-show23': { setUp: true, installedCopy: true }, 'remove-game-copy': true });
    await view.clock.advance(0);
    let confirm;
    view.window.showMessageBox = async (...args) => { confirm = args; return 0; };
    view.id('remove-game-copy').click();
    await view.clock.advance(0);
    assert.match(confirm[0], /Remove game copy/);
    assert.equal(view.requests.some(item => item.command === 'remove-game-copy'), false);
    view.window.showMessageBox = async () => 1;
    view.id('remove-game-copy').click();
    await view.clock.advance(0);
    assert.equal(view.requests.some(item => item.command === 'remove-game-copy'), true);
});


test('Home keeps Remove game copy hidden for in-place setup', async () => {
    const view = open({ 'get-show23': { setUp: true, installedCopy: false } });
    await view.clock.advance(0);
    assert.equal(view.id('remove-game-copy').hidden, true);
});


test('package setup requests consent for the exact displayed file before retrying', async () => {
    const path = 'Q:/Fixture/orbis-unpkg.exe';
    let submissions = 0;
    const view = open({
        'setup-show23': () => ++submissions === 1
            ? setupResult({ unpack: stage('stopped', [finding('unpack.consent', 'later', { path, consent: 'digest:path' })]) })
            : setupResult({ unpack: stage('done'), finish: stage('done') })
    });
    let prompt;
    view.window.showMessageBox = async (...args) => { prompt = args; return 1; };
    await submitChecklist(view);
    assert.ok(prompt[1].includes(path));
    assert.match(prompt[1], /will run with your permissions/);
    const calls = view.requests.filter(item => item.command === 'setup-show23');
    assert.equal(calls.length, 2);
    assert.equal(calls[0].payload.unpackerConsent, undefined);
    assert.equal(calls[1].payload.unpackerConsent, 'digest:path');
});

test('package setup passes the keep decision back to the installer', async () => {
    let submissions = 0;
    const view = open({
        'setup-show23': () => ++submissions === 1
            ? setupResult({ unpack: stage('stopped', [finding('unpack.existing', 'later')]) })
            : setupResult({ unpack: stage('not_needed'), finish: stage('done') })
    });
    view.window.showMessageBox = async () => 1;
    await submitChecklist(view);
    const calls = view.requests.filter(item => item.command === 'setup-show23');
    assert.equal(calls.length, 2);
    assert.equal(calls[1].payload.existingCopy, 'keep');
});


test('Play shows preparation and keeps Stop available before the game starts', async () => {
    let preparing = false;
    let stopped = false;
    const view = open({
        'get-show23': { ready: true, folder: 'Q:\\Fixture\\Destination' },
        'play-show23': () => { preparing = true; return true; },
        'stop-play': () => { stopped = true; return true; },
        'get-play': () => stopped ? { phase: 'idle', result: 'stopped' } :
            preparing ? { phase: 'preparing' } : { phase: 'idle' }
    });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(0);
    assert.match(view.id('game-state').textContent, /preparing game files/i);
    assert.equal(view.id('stop-play').hidden, false);
    view.id('stop-play').click();
    await view.clock.advance(250);
    assert.equal(stopped, true);
    assert.equal(view.id('stop-play').hidden, true);
});

test('Play shows Playing and Stop drives the session to a result', async () => {
    let played = false;
    let stopped = false;
    const view = open({
        'get-show23': { ready: true, setUp: true, updated: true },
        'play-show23': () => { played = true; return true; },
        'stop-play': () => { stopped = true; return true; },
        'get-play': () => stopped ? { phase: 'idle', result: 'stopped' } :
            played ? { phase: 'playing' } : { phase: 'idle' }
    });
    await view.clock.advance(0);
    assert.match(view.id('game-source-notice').textContent, /1\.00/);
    view.id('play').click();
    await view.clock.advance(0);
    assert.match(view.id('game-state').textContent, /Playing.*first start/i);
    assert.equal(view.id('stop-play').hidden, false);
    view.id('stop-play').click();
    await view.clock.advance(300);
    assert.equal(view.id('stop-play').hidden, true);
    assert.match(view.id('play-result-text').textContent, /stopped/i);
});

test('Play failure shows the diagnostic log in the result panel', async () => {
    const view = open({
        'get-show23': { ready: true },
        'play-show23': true,
        'get-play': { phase: 'idle', result: 'prepareExit', code: 19, log: 'Preparation failed' }
    });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(0);
    assert.equal(view.id('play-result').hidden, false);
    assert.match(view.id('play-result-text').textContent, /preparation exited with code 19/i);
    assert.equal(view.id('play-result-log').textContent, 'Preparation failed');
});


test('Settings saves a trimmed player name after checking length and characters', async () => {
    const view = open({ 'get-settings': { language: 'en', playerName: '' }, 'save-setting': true });
    await view.clock.advance(0);
    const input = view.id('player-name');
    const save = view.id('save-player-name');
    assert.equal(input.value, '');
    for (const invalid of ['AB', 'ABCDEFGHIJKLMNOPQ', 'Bad!Name', 'No\tTabs', 'Élodie']) {
        input.value = invalid;
        save.click();
        await view.clock.advance(0);
        assert.match(view.id('player-name-status').textContent, /3 to 16/);
    }
    assert.equal(view.requests.filter(row => row.command === 'save-setting').length, 0);
    for (const invalid of ['7Batter', '_Batter', '-Batter']) {
        input.value = invalid;
        input.dispatchEvent(new view.window.Event('input', { bubbles: true }));
        assert.match(view.id('player-name-status').textContent, /Start with a letter.*3 to 16/);
        save.click();
        await view.clock.advance(0);
        assert.match(view.id('player-name-status').textContent, /Start with a letter/);
    }
    assert.equal(view.requests.filter(row => row.command === 'save-setting').length, 0);
    input.value = '  Batter_3-Home  ';
    save.click();
    await view.clock.advance(0);
    const saved = view.requests.find(row => row.command === 'save-setting');
    assert.equal(saved.payload.key, 'playerName');
    assert.equal(saved.payload.value, 'Batter_3-Home');
    assert.equal(input.value, 'Batter_3-Home');
});

test('Settings refuses a space in the player name, which the game shows as X', async () => {
    const view = open({ 'get-settings': { language: 'en', playerName: '' }, 'save-setting': true });
    await view.clock.advance(0);
    const input = view.id('player-name');
    assert.doesNotMatch(view.id('player-name-help').textContent, /space/i);
    input.value = 'RC';
    input.dispatchEvent(new view.window.Event('input', { bubbles: true }));
    await view.clock.advance(0);
    assert.equal(view.id('player-name-status').hidden, true, 'a short name is only checked on save');
    input.value = 'RC T';
    input.dispatchEvent(new view.window.Event('input', { bubbles: true }));
    await view.clock.advance(0);
    assert.match(view.id('player-name-status').textContent, /cannot show a space.*hyphen or an underscore/);
    input.value = 'RC Tester';
    view.id('save-player-name').click();
    await view.clock.advance(0);
    assert.match(view.id('player-name-status').textContent, /cannot show a space/);
    assert.equal(view.requests.filter(row => row.command === 'save-setting').length, 0);
    input.value = 'RC_Tester';
    input.dispatchEvent(new view.window.Event('input', { bubbles: true }));
    await view.clock.advance(0);
    assert.equal(view.id('player-name-status').hidden, true);
    view.id('save-player-name').click();
    await view.clock.advance(0);
    assert.equal(view.requests.find(row => row.command === 'save-setting').payload.value, 'RC_Tester');
});

test('An adjusted player name is shown on Home and Settings until a name is saved', async () => {
    const view = open({
        'get-settings': { language: 'en', playerName: 'Batter', playerNameReplaced: '7Batter' },
        'get-show23': { ready: true },
        'save-setting': true
    });
    await view.clock.advance(0);
    const notice = /“7Batter”.*updated to “Batter”/;
    assert.match(view.id('player-name-warning').textContent, notice);
    assert.equal(view.id('player-name-warning').hidden, false);
    assert.match(view.id('player-name-status').textContent, notice);
    assert.equal(view.id('player-name').value, 'Batter');
    view.id('save-player-name').click();
    await view.clock.advance(0);
    assert.equal(view.requests.find(row => row.command === 'save-setting').payload.value, 'Batter');
    assert.match(view.id('player-name-status').textContent, /saved/);
    assert.equal(view.id('player-name-warning').hidden, true);
});

test('First Play refuses a space in the typed name', async () => {
    const view = open({
        'get-settings': { language: 'en', playerName: '' },
        'get-show23': { ready: true },
        'suggest-player-name': 'Suggested',
        'save-setting': true, 'play-show23': true, 'get-play': { phase: 'idle', result: 'finished' }
    });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(0);
    const input = view.id('first-player-name');
    input.value = 'Two Words';
    input.dispatchEvent(new view.window.Event('input', { bubbles: true }));
    await view.clock.advance(0);
    assert.match(view.id('first-player-name-error').textContent, /cannot show a space/);
    view.id('save-player-name-play').click();
    await view.clock.advance(0);
    assert.equal(view.id('player-name-dialog').hidden, false);
    assert.equal(view.requests.some(row => row.command === 'play-show23'), false);
    input.value = 'Two-Words';
    view.id('save-player-name-play').click();
    await view.clock.advance(0);
    assert.equal(view.requests.find(row => row.command === 'play-show23').payload.playerName, 'Two-Words');
});

test('Player name messages in every language explain the first letter and retain both names in the notice', async () => {
    const view = open();
    await view.clock.advance(0);
    const i18n = view.window.LauncherI18n;
    const english = {};
    const firstLetterRule = { en: /Start with a letter/, fr: /Commencez par une lettre/,
        es: /Empieza con una letra/, ru: /Начните с латинской буквы/ };
    for (const language of ['en', 'fr', 'es', 'ru']) {
        i18n.setLanguage(language);
        for (const key of ['rules', 'noSpaces', 'replaced']) {
            const text = i18n.t('playerName.' + key, { old: 'RC Tester', name: 'RC_Tester' });
            assert.notEqual(text, 'playerName.' + key, `${language} ${key}`);
            if (language === 'en') english[key] = text;
            else assert.notEqual(text, english[key], `${language} ${key} is translated`);
        }
        assert.doesNotMatch(i18n.t('playerName.rules'), /space|espace|espacio|пробел/i, language);
        assert.match(i18n.t('playerName.rules'), firstLetterRule[language], language);
        assert.match(i18n.t('playerName.noSpaces'), /X/, language);
        const replaced = i18n.t('playerName.replaced', { old: 'RC Tester', name: 'RC_Tester' });
        assert.ok(replaced.includes('RC Tester') && replaced.includes('RC_Tester'), language);
    }
});

test('First Play prefills a name and validates before saving and starting', async () => {
    const view = open({
        'get-settings': { language: 'en', playerName: '' },
        'get-show23': { ready: true },
        'suggest-player-name': 'Suggested',
        'save-setting': true, 'play-show23': true, 'get-play': { phase: 'idle', result: 'finished' }
    });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(0);
    const input = view.id('first-player-name');
    const dialog = view.id('player-name-dialog');
    const submit = view.id('save-player-name-play');
    assert.equal(dialog.hidden, false);
    assert.equal(input.value, 'Suggested');
    assert.equal(view.document.activeElement, input);
    input.value = '?';
    submit.click();
    await view.clock.advance(0);
    assert.equal(dialog.hidden, false);
    assert.equal(view.requests.some(row => row.command === 'play-show23'), false);
    input.value = '  Edited_Name  ';
    submit.click();
    await view.clock.advance(0);
    assert.equal(dialog.hidden, true);
    const relevant = view.requests.filter(row => ['save-setting', 'play-show23'].includes(row.command));
    assert.equal(relevant[0].payload.value, 'Edited_Name');
    assert.equal(relevant[1].payload.playerName, 'Edited_Name');
    view.id('play').click();
    await view.clock.advance(0);
    assert.equal(view.requests.filter(row => row.command === 'suggest-player-name').length, 1);
    assert.equal(view.requests.filter(row => row.command === 'play-show23').length, 2);
});

test('Dismissing the name prompt saves the suggestion and starts Play', async () => {
    for (const method of ['close', 'escape']) {
        const view = open({
            'get-settings': { language: 'en', playerName: '' },
            'get-show23': { ready: true },
            'suggest-player-name': 'Suggested',
            'save-setting': true, 'play-show23': true, 'get-play': { phase: 'idle', result: 'finished' }
        });
        await view.clock.advance(0);
        view.id('play').click();
        await view.clock.advance(0);
        view.id('first-player-name').value = 'Discard Me';
        if (method === 'escape') {
            view.id('first-player-name').dispatchEvent(new view.window.KeyboardEvent('keydown', { key: 'Escape', bubbles: true }));
        } else view.id('dismiss-player-name').click();
        await view.clock.advance(0);
        assert.equal(view.id('player-name-dialog').hidden, true);
        assert.equal(view.requests.find(row => row.command === 'save-setting').payload.value, 'Suggested');
        assert.equal(view.requests.find(row => row.command === 'play-show23').payload.playerName, 'Suggested');
    }
});

test('Play shows an engine failure and its log', async () => {
    let finished = false;
    const view = open({
        'get-show23': { ready: true },
        'play-show23': true,
        'get-play': () => finished ? { phase: 'idle', result: 'engineExit', code: 12, log: 'Runtime failed' } :
            { phase: 'playing' }
    });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(0);
    assert.match(view.id('game-state').textContent, /Playing.*first start/i);
    finished = true;
    await view.clock.advance(250);
    assert.match(view.id('play-result-text').textContent, /engine exited with code 12/);
    assert.equal(view.id('play-result-log').textContent, 'Runtime failed');
});


test('Cards shows import progress, then the completed count and date', async () => {
    let running = false;
    let done = false;
    const view = open({
        'get-settings': { language: 'en' },
        'get-show23': { ready: true },
        'get-card-import': () => done ? { result: 'complete', cards: 4101, date: '2026-11-21' } :
            running ? { busy: true, page: 17, total: 165 } : { gameUpdate: true },
        'start-card-import': () => { running = true; return 'started'; }
    });
    await view.clock.advance(0);
    assert.match(view.id('cards-status').textContent, /not imported/i);
    view.id('import-cards').click();
    await view.clock.advance(0);
    assert.equal(view.id('cards-progress').getAttribute('value'), '17');
    assert.match(view.id('cards-progress-text').textContent, /17.*165/);
    assert.equal(view.id('play').disabled, false);
    done = true;
    await view.clock.advance(250);
    assert.match(view.id('cards-status').textContent, /4,101.*2026/);
    assert.equal(view.id('import-cards').textContent, 'Download special cards');
    assert.equal(view.id('play').disabled, false);
});

test('Play stays enabled even when a card download holds the runtime lease', async () => {
    let running = false;
    let done = false;
    const view = open({
        'get-settings': { language: 'en' },
        // The launcher reports the runtime in use while the import holds it.
        'get-show23': () => ({ ready: true, runtimeInUse: running && !done, cardImporting: running && !done }),
        'get-card-import': () => done ? { result: 'complete', cards: 4101, date: '2026-11-21' } :
            running ? { busy: true, page: 1, total: 3 } : { gameUpdate: true },
        'start-card-import': () => { running = true; return 'started'; }
    });
    await view.clock.advance(0);
    view.id('import-cards').click();
    await view.clock.advance(0);
    // Something reads the tile's status mid-import (a downloaded set, a tile switch).
    view.document.dispatchEvent(new view.window.CustomEvent('game-runtime-ready', { detail: { game: 'show23' } }));
    await view.clock.advance(0);
    assert.equal(view.id('play').disabled, false);
    done = true;
    await view.clock.advance(250);
    await view.clock.advance(0);
    assert.match(view.id('cards-status').textContent, /4,101/);
    assert.equal(view.id('play').disabled, false);
});

test('Cards shows the day the import finished on this PC, not the UTC day of its folder', async () => {
    // Finished at 18:12 on 28 Nov in Texas, which is already 29 Nov in UTC (the folder's name).
    // Deleting TZ leaves Node in the last zone: the zone goes back by its name.
    const zone = Intl.DateTimeFormat().resolvedOptions().timeZone;
    process.env.TZ = 'America/Chicago';
    try {
        for (const [reply, day] of [
            [{ cards: 4101, date: '2026-11-29', finished: '2026-11-29T00:12:38.417116+00:00' }, /4,101.*28 Nov 2026/],
            [{ cards: 4101, date: '2026-11-29' }, /4,101.*29 Nov 2026/]
        ]) {
            const view = open({
                'get-settings': { language: 'en' },
                'get-show23': { ready: true },
                'get-card-import': reply
            });
            await view.clock.advance(0);
            assert.match(view.id('cards-status').textContent, day);
        }
    } finally {
        process.env.TZ = zone;
    }
});

test('Play refused while another task runs says which one', async () => {
    for (const [reason, text] of [
        ['busyCards', /special-card import/i], ['busyVerify', /Verify Files/], ['busySetup', /Set up/],
        ['busyRuntime', /engine and server/i], ['busyPlay', /still running/i],
        ['busyOther', /another program/i], [false, /launcher is busy/i]
    ]) {
        const view = open({
            'get-show23': { ready: true },
            'play-show23': reason,
            'get-play': { phase: 'idle' }
        });
        await view.clock.advance(0);
        view.id('play').click();
        await view.clock.advance(0);
        assert.equal(view.id('play-result').hidden, false, String(reason));
        assert.match(view.id('play-result-text').textContent, text);
        assert.equal(view.id('play').disabled, false);
    }
});

test('Cards reports a resumable network failure and supports Cancel', async () => {
    let outcome = { result: 'network', gameUpdate: true };
    const view = open({
        'get-settings': { language: 'en' },
        'get-show23': { ready: true },
        'get-card-import': () => outcome,
        'start-card-import': () => { outcome = { busy: true }; return 'started'; },
        'cancel-card-import': () => { outcome = { result: 'canceled' }; return true; }
    });
    await view.clock.advance(0);
    assert.match(view.id('cards-result').textContent, /finished pages and pictures are kept/i);
    view.id('import-cards').click();
    await view.clock.advance(0);
    view.id('cancel-card-import').click();
    await view.clock.advance(250);
    assert.equal(view.id('cancel-card-import').hidden, true);
    assert.match(view.id('cards-result').textContent, /canceled/i);
});

// What get-card-import reports while it follows an importer's output.
function cardImportView(states) {
    let state = { gameUpdate: true };
    const view = open({
        'get-settings': { language: 'en' },
        'get-show23': { ready: true },
        'get-card-import': () => state,
        'start-card-import': () => { state = states.shift(); return 'started'; }
    });
    view.next = async (reply, ms = 250) => { state = reply; await view.clock.advance(ms); };
    return view;
}

test('Cards shows the picture downloads of an importer that counts them, with the time left', async () => {
    const view = cardImportView([{ busy: true, page: 100, total: 165, gameUpdate: false }]);
    await view.clock.advance(0);
    view.id('import-cards').click();
    await view.clock.advance(0);
    assert.equal(view.id('cards-pictures-row').hidden, true, 'no pictures row while pages load');
    assert.match(view.id('cards-progress-text').textContent, /Page 100 of 165/);

    // The pages are done; the importer said how many pictures it downloads. First estimate: 0.86 s each.
    await view.next({ busy: true, page: 165, total: 165, pictures: 0, pictureTotal: 3961, gameUpdate: false });
    assert.equal(view.id('cards-pictures-row').hidden, false);
    assert.equal(view.id('cards-pictures').getAttribute('max'), '3961');
    assert.equal(view.id('cards-pictures').getAttribute('value'), '0');
    assert.equal(view.id('cards-pictures-text').textContent, 'Card pictures: 0 of 3,961 · about 57 min left');
    assert.match(view.id('cards-progress-text').textContent, /Page 165 of 165/);

    // 120 pictures in 100 s: the pace measured here, 0.83 s each.
    await view.next({ busy: true, page: 165, total: 165, pictures: 120, pictureTotal: 3961, gameUpdate: false }, 100000);
    assert.equal(view.id('cards-pictures').getAttribute('value'), '120');
    assert.equal(view.id('cards-pictures-text').textContent, 'Card pictures: 120 of 3,961 · about 54 min left');
    await view.next({ busy: true, page: 165, total: 165, pictures: 3950, pictureTotal: 3961 });
    assert.equal(view.id('cards-pictures-text').textContent, 'Card pictures: 3,950 of 3,961 · less than a minute left');
    await view.next({ busy: true, page: 165, total: 165, pictures: 3961, pictureTotal: 3961 });
    assert.equal(view.id('cards-pictures-text').textContent, 'Card pictures: 3,961 of 3,961');

    await view.next({ result: 'complete', cards: 4101, date: '2026-11-21' });
    assert.equal(view.id('cards-pictures-row').hidden, true);
    assert.equal(view.id('cards-progress-row').hidden, true);
    assert.match(view.id('cards-status').textContent, /4,101/);
});

test('Cards says hours when the pictures take more than an hour', async () => {
    const view = cardImportView([{ busy: true, page: 165, total: 165, pictures: 0, pictureTotal: 5000 }]);
    await view.clock.advance(0);
    view.id('import-cards').click();
    await view.clock.advance(0);
    assert.equal(view.id('cards-pictures-text').textContent, 'Card pictures: 0 of 5,000 · about 1 h 12 min left');
});

test('Cards shows nothing more after the pages when no picture is missing', async () => {
    const view = cardImportView([{ busy: true, page: 165, total: 165, pictures: 0, pictureTotal: 0 }]);
    await view.clock.advance(0);
    view.id('import-cards').click();
    await view.clock.advance(0);
    assert.equal(view.id('cards-pictures-row').hidden, true);
    assert.match(view.id('cards-progress-text').textContent, /Page 165 of 165/);
});

test('Cards keeps moving after the last page of an importer that does not count its pictures', async () => {
    // The 0.2.9 runtime's importer: "Page 165 of 165", then nothing until it is done.
    const view = cardImportView([{ busy: true, page: 164, total: 165 }]);
    await view.clock.advance(0);
    view.id('import-cards').click();
    await view.clock.advance(0);
    assert.equal(view.id('cards-pictures-row').hidden, true);
    await view.next({ busy: true, page: 165, total: 165 });
    assert.equal(view.id('cards-pictures-row').hidden, false);
    assert.equal(view.id('cards-pictures-text').textContent, 'Downloading card pictures…');
    assert.equal(view.id('cards-pictures').hasAttribute('value'), false, 'an indeterminate bar moves on its own');
    assert.equal(view.id('cancel-card-import').hidden, false);
    await view.next({ busy: true, page: 165, total: 165, canceling: true }, 60000);
    assert.equal(view.id('cards-progress-text').textContent, 'Canceling…');
    await view.next({ result: 'canceled' });
    assert.equal(view.id('cards-pictures-row').hidden, true);
    assert.match(view.id('cards-result').textContent, /pages and pictures are kept/);
});

test('Cards says what the first import costs with and without the 1.21 update', async () => {
    for (const [reply, note] of [
        [{ gameUpdate: true }, /Usually a few minutes\.$/],
        [{ gameUpdate: false }, /Without the 1\.21 update.*about an hour.*much faster/],
        [{}, /A few minutes to about an hour on a first import\.$/]
    ]) {
        const view = open({ 'get-settings': { language: 'en' }, 'get-show23': { ready: true }, 'get-card-import': reply });
        await view.clock.advance(0);
        assert.match(view.id('cards-note').textContent, note);
        assert.doesNotMatch(view.id('cards-note').textContent, /35 MB/);
    }
});

test('Show 23 confirms a base-game first download and starts updated or completed imports directly', async () => {
    for (const [cards, prompt] of [
        [{ gameUpdate: false }, true], [{}, true], [{ gameUpdate: true }, false],
        [{ gameUpdate: false, date: '2026-11-29', cards: 4101 }, false]
    ]) {
        const view = open({
            'get-settings': { language: 'en' },
            // A home refresh can still have a runtime-use snapshot after the card status is available.
            'get-show23': { ready: true, runtimeInUse: cards.gameUpdate === false },
            'get-card-import': cards, 'start-card-import': 'started'
        }, ['ui/message-box.js']);
        await view.clock.advance(0);
        const starts = () => view.requests.filter(row => row.command === 'start-card-import').length;
        const box = view.id('message-box');
        view.id('import-cards').click();
        await view.clock.advance(0);
        assert.equal(box.classList.contains('visible'), prompt);
        assert.equal(starts(), prompt ? 0 : 1);
        if (!prompt) continue;
        assert.match(box.querySelector('.mb-content').textContent, /about an hour.*keep using.*cancel.*continues/i);
        const [later, download] = box.querySelectorAll('button');
        assert.equal(later.textContent, 'Not now');
        assert.ok(later.hasAttribute('data-escape'));
        view.window.FocusNav.press('Escape', 'pad');
        await view.clock.advance(0);
        assert.equal(starts(), 0);
        view.id('import-cards').click();
        await view.clock.advance(0);
        const confirm = box.querySelectorAll('button')[1];
        assert.equal(confirm.textContent, 'Download');
        confirm.focus();
        view.window.FocusNav.press('Enter', 'keyboard');
        await view.clock.advance(0);
        assert.equal(starts(), 1);
    }
});

test('Cards: the picture strings exist in every language', async () => {
    const view = open();
    await view.clock.advance(0);
    const i18n = view.window.LauncherI18n;
    const english = {};
    for (const language of ['en', 'fr', 'es', 'ru']) {
        i18n.setLanguage(language);
        for (const key of ['note', 'noteBase', 'noteUnknown', 'picturesWaiting', 'leftUnderMinute', 'catalogueNote',
            'firstShow20', 'firstLong', 'canCancel', 'resumes', 'estimating', 'networkShow20', 'canceledShow20',
            'serverRunningShow20']) {
            const text = i18n.t('cards.' + key);
            assert.notEqual(text, 'cards.' + key, language + ' ' + key);
            if (language === 'en') english[key] = text;
            else assert.notEqual(text, english[key], language + ' ' + key);
        }
        assert.match(i18n.t('cards.pictures', { done: '12', total: '3,961' }), /12.*3,961/, language);
        assert.match(i18n.t('cards.leftMinutes', { minutes: 54 }), /54/, language);
        assert.match(i18n.t('cards.leftHours', { hours: 1, minutes: 0 }), /1.*0/, language);
        assert.match(i18n.t('cards.noteBase'), /1\.21/, language);
    }
});

test('Cards explains why Offline mode or Play disables import', async () => {
    for (const [offline, blocked, explanation] of [[true, 'offline', /offline/i], [false, 'playing', /stop.*game/i]]) {
        const view = open({
            'get-settings': { language: 'en', offline },
            'get-show23': { ready: true },
            'get-card-import': { blocked }
        });
        await view.clock.advance(0);
        assert.equal(view.id('import-cards').disabled, true);
        assert.match(view.id('cards-blocked').textContent, explanation);
    }
});


test('Finishing setup offers optional import only once', async () => {
    let submitted = false;
    const view = open({
        'get-settings': { language: 'en', offline: false, playerName: 'Player' },
        'get-show23': () => ({ ready: submitted, setUp: submitted }),
        'setup-show23': () => { submitted = true; return { busy: true }; },
        'get-setup-inputs': setupResult({ finish: stage('done') }),
        'save-setting': true,
        'get-card-import': { gameUpdate: false }
    });
    await submitChecklist(view);
    assert.equal(view.messages.length, 1);
    assert.equal(view.messages[0][0], 'Import special cards now?');
    assert.match(view.messages[0][1], /about an hour.*keep using.*cancel.*continues/i);
    assert.equal(view.requests.filter(row => row.command === 'start-card-import').length, 0);
    assert.ok(view.requests.some(row => row.command === 'save-setting' && row.payload.key === 'cardsOffered'));
    view.id('setup-done').click();
    await view.clock.advance(0);
    await submitChecklist(view);
    assert.equal(view.messages.length, 1);
});

test('Cards displays the log path on other import failures', async () => {
    const view = open({
        'get-settings': { language: 'en' },
        'get-show23': { ready: true },
        'get-card-import': { result: 'failed', log: 'Q:/Fixture/card-import.log' }
    });
    await view.clock.advance(0);
    assert.match(view.id('cards-result').textContent, /import failed.*card-import\.log/i);
});


if (process.env.LAUNCHER_CARD_UI_EVIDENCE === '1') {
    test('Cards captures fixture states for review', async () => {
        const fs = require('node:fs');
        const path = require('node:path');
        const destination = path.resolve(__dirname, '../../../build/card-import-evidence');
        fs.mkdirSync(destination, { recursive: true });
        const escape = value => String(value).replaceAll('&', '&amp;').replaceAll('<', '&lt;')
            .replaceAll('>', '&gt;').replaceAll('"', '&quot;');
        function markup(node) {
            if (!node.tagName) return escape(node.textContent);
            const tag = node.tagName.toLowerCase();
            const attr = ['id', 'class', 'role', 'max', 'value', 'for', 'aria-labelledby', 'aria-modal']
                .filter(key => node.hasAttribute(key)).map(key => ' ' + key + '="' + escape(node.getAttribute(key)) + '"').join('');
            return '<' + tag + attr + (node.hidden ? ' hidden' : '') + (node.disabled ? ' disabled' : '') + '>' +
                Array.from(node.childNodes, markup).join('') + '</' + tag + '>';
        }
        const css = fs.readFileSync(path.resolve(__dirname, '../../launcher-ui/assets/css/main.css'), 'utf8');
        const complete = { cards: 4101, date: '2026-11-21' };
        const states = {
            empty: {}, importing: { busy: true, page: 73, total: 165 }, imported: complete,
            pictures: { busy: true, page: 165, total: 165, pictures: 120, pictureTotal: 3961, gameUpdate: false },
            picturesUncounted: { busy: true, page: 165, total: 165, gameUpdate: true },
            network: { ...complete, result: 'network' }, offline: { blocked: 'offline' },
            confirmation: { gameUpdate: false }
        };
        const rows = [];
        for (const [name, cards] of Object.entries(states)) {
            const view = open({
                'get-settings': { language: 'en', playerName: 'Player' },
                'get-show23': { ready: true, setUp: true },
                'get-card-import': cards
            }, ['ui/message-box.js']);
            await view.clock.advance(0);
            if (name === 'confirmation') {
                view.id('import-cards').click();
                await view.clock.advance(0);
            }
            const panel = view.id('cards-title').parentNode;
            const content = name === 'confirmation' ? view.id('message-box').querySelector('.dialog') : panel;
            rows.push('<article><h2>' + escape(name) + '</h2>' + markup(content) + '</article>');
        }
        fs.writeFileSync(path.join(destination, 'cards-states.html'),
            '<!doctype html><meta charset="utf-8"><title>Cards interface fixtures</title>' +
                '<style>' + css + '\nbody{height:auto;overflow:auto;padding:24px;display:grid;gap:22px}' +
                'article{max-width:760px}.dialog{position:relative}</style>' + rows.join(''), 'utf8');
    });
}


test('Settings groups controls by the player tasks in every language', async () => {
    const expected = [
        ['settings-all-games', ['player-name', 'fullscreen', 'discord-presence', 'minimize-on-play', 'minimize-to-tray']],
        ['settings-launcher', ['language', 'channel', 'check-parts', 'offline', 'location', 'switch-mode']],
        ['settings-advanced', ['settings-unpacker-path', 'import-source', 'import-show23-pc',
            'import-show23-pc-pick', 'use-this-copy', 'developer-versus']]
    ];
    const headings = {
        en: ['All games', 'Launcher', 'Advanced'],
        fr: ['Tous les jeux', 'Lanceur', 'Avancé'],
        es: ['Todos los juegos', 'Iniciador', 'Avanzado'],
        ru: ['Все игры', 'Лаунчер', 'Дополнительно']
    };
    for (const [language, labels] of Object.entries(headings)) {
        const view = open({ 'get-settings': { language } });
        await view.clock.advance(0);
        view.id('settings').click();
        await view.clock.advance(0);
        const cards = [...view.id('settings-page').querySelectorAll('.panel')];
        assert.deepEqual(cards.map(card => card.id), expected.map(([id]) => id));
        assert.deepEqual(cards.map(card => card.querySelector('.section-h').textContent), labels);
        expected.forEach(([id, controls]) => {
            assert.deepEqual(controls, [...view.id(id).querySelectorAll('[id]')]
                .map(control => control.id).filter(control => controls.includes(control)));
        });
    }
});

test('Advanced starts collapsed and stays open while navigating within this session', async () => {
    const view = open();
    await view.clock.advance(0);
    const advanced = view.id('settings-advanced');
    assert.equal(advanced.tagName, 'DETAILS');
    assert.equal(advanced.open, false);
    assert.equal(advanced.querySelector('details').open, false);
    advanced.open = true;
    view.id('support').click();
    view.id('settings').click();
    await view.clock.advance(0);
    assert.equal(advanced.open, true);
});

test('Resolution defaults to 1080p and saves either choice', async () => {
    let resolution;
    const view = open({
        'get-show23': { ready: true, setUp: true },
        'get-settings': () => ({ language: 'en', resolution }),
        'save-setting': (_requests, payload) => {
            assert.equal(payload.key, 'resolution');
            assert.equal(payload.game, 'show23');
            resolution = payload.value;
            return true;
        }
    });
    await view.clock.advance(0);
    const choice = view.id('resolution');
    assert.equal(choice.tagName, 'SELECT');
    assert.equal(choice.value, '1080p');
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    choice.focus();
    const nav = view.window.FocusNav;
    nav.press('Enter', 'pad');
    nav.press('ArrowUp', 'pad');
    nav.press('Enter', 'pad');
    await view.clock.advance(0);
    assert.equal(resolution, '720p');
    assert.equal(choice.value, '720p');
    choice.value = '1080p';
    choice.dispatchEvent(new view.window.Event('change', { bubbles: true }));
    await view.clock.advance(0);
    assert.equal(resolution, '1080p');
    assert.equal(choice.value, '1080p');
});

test('the Show 23 Cards panel exposes Unlock all cards when its profile is available', async () => {
    let unlockAllCards = false;
    const view = open({
        'get-settings': () => ({ language: 'en', unlockAllCardsAvailable: true, unlockAllCards }),
        'save-setting': (_requests, payload) => {
            assert.equal(payload.key, 'unlockAllCards');
            assert.ok(payload.value === 'true' || payload.value === 'false');
            unlockAllCards = payload.value === 'true';
            return true;
        }
    });
    await view.clock.advance(0);
    const toggle = view.id('unlock-all-cards');
    assert.equal(view.id('cards-panel').contains(toggle), true);
    assert.equal(view.id('cards-panel').hidden, false);
    assert.equal(view.id('settings-page').contains(toggle), false);
    assert.equal(toggle.checked, false);
    assert.equal(toggle.disabled, false);
    toggle.checked = true;
    toggle.dispatchEvent(new view.window.Event('change', { bubbles: true }));
    await view.clock.advance(0);
    assert.equal(unlockAllCards, true);
    assert.equal(toggle.checked, true);
    toggle.checked = false;
    toggle.dispatchEvent(new view.window.Event('change', { bubbles: true }));
    await view.clock.advance(0);
    assert.equal(unlockAllCards, false);
    assert.equal(toggle.checked, false);
});

test('Play explains when preparation did not produce a usable cache', async () => {
    const view = open({
        'get-show23': { ready: true },
        'play-show23': true,
        'get-play': { phase: 'idle', result: 'prepareOutput' }
    });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(0);
    assert.match(view.id('play-result-text').textContent, /usable cache/i);
});


if (process.env.LAUNCHER_SETTINGS_UI_EVIDENCE === '1') {
    test('Settings exports localized layouts for visual review', async () => {
        const fs = require('node:fs');
        const path = require('node:path');
        const ui = path.resolve(__dirname, '../../launcher-ui');
        const destination = path.resolve(__dirname, '../../../build/settings-evidence');
        fs.mkdirSync(destination, { recursive: true });
        for (const language of ['en', 'fr', 'es', 'ru']) {
            const view = open({
                'get-settings': {
                    language, playerName: 'Player', resolution: '1080p', channel: 'stable',
                    unpacker: 'Q:\\Tools\\orbis-unpkg.exe', offline: true, offlineSaved: true
                },
                'get-parts': {
                    parts: ['launcher', 'emulator', 'server', 'profile'].map(part => ({
                        part, version: '0.1.1'
                    }))
                }
            });
            await view.clock.advance(0);
            view.id('settings').click();
            await view.clock.advance(0);
            view.id('location-portable').click();
            await view.clock.advance(0);

            // Reflect harness-only form properties in the exported static document.
            for (const input of view.document.querySelectorAll('input')) {
                if (input.value) input.setAttribute('value', input.value);
                if (input.checked) input.setAttribute('checked', '');
            }
            for (const select of view.document.querySelectorAll('select')) {
                for (const option of select.options) {
                    if (option.value === select.value) option.setAttribute('selected', '');
                    else option.removeAttribute('selected');
                }
            }
            const source = fs.readFileSync(path.join(ui, 'main.html'), 'utf8');
            const uri = require('node:url').pathToFileURL(ui + path.sep).href;
            const header = source.slice(0, source.indexOf('<body>'))
                .replace(/<meta http-equiv="Content-Security-Policy"[^>]*>\s*/g, '')
                .replace(/<script[^>]*><\/script>\s*/g, '')
                .replace('<head>', '<head><base href="' + uri + '">');
            fs.writeFileSync(path.join(destination, 'settings-' + language + '.html'),
                header + '<body>' + view.document.body.innerHTML + '</body></html>', 'utf8');
        }
    });
}


test('Launcher shortcuts action and confirmation are localized in all four languages', async () => {
    const labels = {
        en: ['Use this copy for shortcuts', 'Both shortcuts now open this copy.'],
        fr: ['Utiliser cette copie pour les raccourcis', 'Les deux raccourcis ouvrent maintenant cette copie.'],
        es: ['Usar esta copia para los accesos directos', 'Los dos accesos directos abren ahora esta copia.'],
        ru: ['Использовать эту копию для ярлыков', 'Теперь оба ярлыка открывают эту копию.']
    };
    for (const [language, [label, confirmation]] of Object.entries(labels)) {
        const view = open({ 'get-settings': { language }, 'use-this-copy': { desktop: true, startMenu: true } });
        await view.clock.advance(0);
        view.id('settings').click();
        await view.clock.advance(0);
        const action = view.id('use-this-copy');
        assert.equal(action.textContent.trim(), label);
        action.click();
        await view.clock.advance(0);
        assert.equal(view.requests.filter(entry => entry.command === 'use-this-copy').length, 1);
        assert.deepEqual(view.toasts.at(-1), [confirmation, 'success']);
    }
});

test('Launcher shortcuts action reports a partial update', async () => {
    const view = open({
        'get-settings': { language: 'en' }, 'use-this-copy': { desktop: true, startMenu: false }
    });
    await view.clock.advance(0);
    view.id('settings').click();
    await view.clock.advance(0);
    view.id('use-this-copy').click();
    await view.clock.advance(0);
    assert.deepEqual(view.toasts.at(-1), ['Updated the desktop shortcut. Could not update the Start menu shortcut.', 'error']);
});


test('Bundled parts identify the launcher download in every language', async () => {
    const labels = {
        en: ['Included with the launcher', 'Bundled in the launcher download.'],
        fr: ['Inclus avec le lanceur', 'Fait partie du téléchargement du lanceur.'],
        es: ['Incluido con el iniciador', 'Incluido en la descarga del iniciador.'],
        ru: ['Входит в комплект лаунчера', 'Входит в загружаемый комплект лаунчера.']
    };
    for (const [language, [label, hint]] of Object.entries(labels)) {
        const view = open({
            'get-settings': { language, offline: false, channel: 'stable' },
            'get-parts': { parts: [
                { part: 'emulator', version: '0.1.0', bundled: true, state: 'unpublished' },
                { part: 'server', version: '0.1.0', bundled: true, state: 'available', availableVersion: '0.1.3' },
                { part: 'profile', version: '0.1.0', bundled: true, state: 'error', status: 'Bad manifest' }
            ] }
        }, ['app/game-channel-view.js']);
        await view.clock.advance(0);
        view.id('settings').click();
        await view.clock.advance(0);
        assert.equal(view.id('game-channel-status-show23').textContent, label);
        assert.equal(view.id('game-channel-status-show23').title, hint);
    }
});

test('Versions rows name the source of the active runtime in every language', async () => {
    const labels = {
        en: { launcher: ['Included with the launcher', 'Bundled in the launcher download.'],
              channel: ['Downloaded update', 'Downloaded by this launcher as an engine and server update.'],
              install: ['From the install folder', 'Already in the install folder (for example set up by show23-pc), not from this launcher.'] },
        fr: { launcher: ['Inclus avec le lanceur', 'Fait partie du téléchargement du lanceur.'],
              channel: ['Mise à jour téléchargée', 'Téléchargée par ce lanceur comme mise à jour des fichiers du jeu.'],
              install: ['Depuis le dossier d’installation', 'Déjà présent dans le dossier d’installation (par exemple installé par show23-pc), pas fourni par ce lanceur.'] },
        es: { launcher: ['Incluido con el iniciador', 'Incluido en la descarga del iniciador.'],
              channel: ['Actualización descargada', 'Descargada por este iniciador como actualización de los archivos del juego.'],
              install: ['Desde la carpeta de instalación', 'Ya estaba en la carpeta de instalación (por ejemplo, instalado por show23-pc), no viene de este iniciador.'] },
        ru: { launcher: ['Входит в комплект лаунчера', 'Входит в загружаемый комплект лаунчера.'],
              channel: ['Загруженное обновление', 'Загружено этим лаунчером как обновление файлов игры.'],
              install: ['Из папки установки', 'Уже было в папке установки (например, установлено через show23-pc), а не получено от этого лаунчера.'] }
    };
    for (const [language, sources] of Object.entries(labels)) {
        for (const [source, [label, hint]] of Object.entries(sources)) {
            const view = open({
                'get-settings': { language, offline: false, channel: 'stable' },
                'get-parts': { parts: [
                    { part: 'launcher', version: '1.0.0' },
                    { part: 'emulator', version: '0.2.10', bundled: true, source, state: 'unpublished' },
                    { part: 'server', version: '0.2.10', bundled: true, source, state: 'available', availableVersion: '0.2.11' },
                    { part: 'profile', version: '0.2.10', bundled: true, source }
                ] }
            }, ['app/game-channel-view.js']);
            await view.clock.advance(0);
            view.id('settings').click();
            await view.clock.advance(0);
            assert.equal(view.id('game-channel-status-show23').textContent, label, language);
            assert.equal(view.id('game-channel-status-show23').title, hint);
        }
    }
});

test('Versions rows without a source keep the launcher wording', async () => {
    const view = open({
        'get-settings': { language: 'en', offline: false, channel: 'stable' },
        'get-parts': { parts: [{ part: 'emulator', version: '0.2.9', bundled: true }, { part: 'server', source: 'channel' }] }
    }, ['app/game-channel-view.js']);
    await view.clock.advance(0);
    assert.equal(view.id('game-channel-status-show23').textContent, 'Included with the launcher');
});

test('an offline launcher with a bundled runtime still shows its installed version', async () => {
    const view = open({
        'get-settings': { language: 'en', offline: true },
        'get-parts': { parts: [{ part: 'emulator', version: '0.2.9', bundled: true }] }
    }, ['app/game-channel-view.js']);
    await view.clock.advance(0);
    assert.match(view.id('game-channel-version-show23').textContent, /0\.2\.9/);
    assert.equal(view.id('game-channel-status-show23').textContent, 'Included with the launcher');
});

test('versioned launch keeps Play and update checks closed until the trial is committed', async () => {
    let polls = 0;
    const view = open({
        'get-settings': { language: 'en', offline: false },
        'get-startup': () => ++polls < 2 ? { waiting: true } : { notices: 'rebuilt\ninvalid-request\n' },
        'get-show23': { ready: true },
        'get-launcher-update': { enabled: true, state: 'idle' }
    });
    await view.clock.advance(0);
    assert.equal(view.id('play').disabled, true);
    assert.match(view.id('startup-notice').textContent, /Confirming/);
    assert.equal(view.requests.some(item => item.command === 'check-launcher-update'), false);
    assert.deepEqual(view.requests.filter(item => ['show', 'confirm-launcher-started'].includes(item.command))
        .map(item => item.command), ['show', 'confirm-launcher-started']);
    await view.clock.advance(101);
    assert.equal(view.id('play').disabled, false);
    assert.match(view.id('startup-notice').textContent, /rebuilt.*invalid version request/);
});

test('versioned launch keeps a deferred start read-only and explains the restart', async () => {
    const view = open({ 'get-startup': { deferred: true }, 'get-show23': { ready: true } });
    await view.clock.advance(0);
    assert.equal(view.id('play').disabled, true);
    assert.equal(view.id('setup-open').inert, true);
    assert.match(view.id('startup-notice').textContent, /Restart the launcher/);
});

test('Home exposes explicit Repair for a damaged runtime and disables it while in use', async () => {
    let inUse = true;
    const view = open({
        'get-show23': () => ({ setUp: true, ready: false, runtimeRepairable: true, runtimeInUse: inUse, runtimeError: 'server/olserver.py' }),
        'repair-runtime': true,
        'get-runtime-repair': { busy: false, success: true }
    });
    await view.clock.advance(0);
    assert.equal(view.id('play').disabled, true);
    assert.equal(view.id('repair-runtime').hidden, false);
    assert.equal(view.id('repair-runtime').disabled, true);
    assert.match(view.id('game-source-notice').textContent, /server\/olserver\.py/);
    inUse = false;
    await view.clock.advance(1000);
    assert.equal(view.id('repair-runtime').disabled, false);
    view.id('repair-runtime').click();
    await view.clock.advance(0);
    assert.equal(view.requests.some(item => item.command === 'repair-runtime'), false);
    assert.equal(view.messages.length, 1);
    assert.match(view.messages[0][1], /same runtime version/);
});

test('Home never offers repair for an unidentifiable runtime', async () => {
    const view = open({ 'get-show23': { setUp: true, ready: false, runtimeError: 'bad runtime marker' } });
    await view.clock.advance(0);
    assert.equal(view.id('play').disabled, true);
    assert.equal(view.id('repair-runtime').hidden, true);
    assert.match(view.id('game-source-notice').textContent, /bad runtime marker/);
});

test('runtime update is confirmed once from Settings and reports the activated version', async () => {
    let installed = false;
    const view = open({
        'get-show23': () => installed ? { ready: true, runtimeRollbackVersion: '0.2.0' } :
            { ready: true, runtimeUpdateVersion: '0.2.1' },
        'change-runtime': () => { installed = true; return true; },
        'get-runtime-repair': { busy: false, success: true }
    }, ['app/game-channel-view.js']);
    view.window.showMessageBox = async () => 1;
    await view.clock.advance(0);
    assert.equal(view.id('update-runtime').hidden, false);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    view.id('settings-update-runtime-show23').click();
    await view.clock.advance(0);
    const requests = view.requests.filter(item => item.command === 'change-runtime');
    assert.equal(requests.length, 1);
    assert.equal(requests[0].payload.version, '0.2.1');
    assert.equal(requests[0].payload.operation, 'update');
    assert.match(view.id('settings-runtime-result-show23').textContent, /Updated the engine and server to 0\.2\.1/);
    assert.equal(view.id('settings-update-runtime-show23').hidden, true);
    assert.equal(view.id('settings-rollback-runtime-show23').hidden, false);
});

test('runtime controls honor Play contention and explain a server-blocked rollback', async () => {
    const view = open({ 'get-show23': { ready: true, runtimeInUse: true, runtimeUpdateVersion: '0.2.1',
        runtimeRollbackBlocked: true } }, ['app/game-channel-view.js']);
    await view.clock.advance(0);
    assert.equal(view.id('update-runtime').disabled, true);
    assert.equal(view.id('settings-update-runtime-show23').disabled, true);
    assert.equal(view.id('settings-rollback-runtime-show23').hidden, true);
    assert.match(view.id('settings-runtime-note-show23').textContent, /newer server/i);
});

test('confirmed Repair reports success and restores Play only after verification', async () => {
    let repaired = false;
    const view = open({
        'get-show23': () => repaired ? { setUp: true, ready: true } :
            { setUp: true, runtimeRepairable: true, runtimeError: 'bad runtime file' },
        'repair-runtime': () => { repaired = true; return true; },
        'get-runtime-repair': { busy: false, success: true }
    }, ['app/game-channel-view.js']);
    view.window.showMessageBox = async () => 1;
    await view.clock.advance(0);
    view.id('repair-runtime').click();
    await view.clock.advance(0);
    assert.ok(view.requests.some(item => item.command === 'repair-runtime'));
    assert.match(view.id('runtime-repair-result').textContent, /Repaired/);
    assert.equal(view.id('play').disabled, false);
    assert.equal(view.id('repair-runtime').hidden, true);
});

test('a ready update disables restart while a runtime session is active', async () => {
    const ready = { enabled: true, state: 'ready', readyVersion: '0.1.3-beta.2', channelChangeAllowed: false };
    const view = open({
        'get-show23': { setUp: true, ready: true, runtimeInUse: true },
        'get-launcher-update': ready,
        'check-launcher-update': ready
    });
    await view.clock.advance(0);
    assert.equal(view.id('launcher-update-action').disabled, true);
    assert.equal(view.id('channel-stable').disabled, true);
});

test('Settings > Launcher offers the launcher update with the same command as the bar', async () => {
    const available = { enabled: true, canInstall: true, state: 'available', latest: '1.9.3', current: '1.9.2', size: 1048576 };
    const view = open({ 'get-settings': { language: 'en', offline: false },
        'get-launcher-update': () => available, 'check-launcher-update': () => available,
        'start-launcher-update': true });
    await view.clock.advance(0);
    view.id('settings').click();
    await view.clock.advance(0);
    const button = view.id('launcher-settings-update');
    assert.equal(button.hidden, false);
    assert.equal(button.textContent, 'Update');
    view.window.showMessageBox = async () => 1;
    // The bar's own button runs act() (the harness does not call onclick); Settings must reach the same command.
    await view.window.LauncherUpdate.act();
    await view.clock.advance(0);
    assert.equal(view.requests.filter(item => item.command === 'start-launcher-update').length, 1);
    view.id('launcher-settings-update').click();
    await view.clock.advance(0);
    assert.equal(view.requests.filter(item => item.command === 'start-launcher-update').length, 2);
});

test('Settings hides the launcher update button when none is offered', async () => {
    let status = { enabled: true, canInstall: true, state: 'up-to-date', current: '1.9.2' };
    const view = open({ 'get-settings': { language: 'en', offline: false },
        'get-launcher-update': () => status, 'check-launcher-update': () => status });
    await view.clock.advance(0);
    view.id('settings').click();
    await view.clock.advance(0);
    assert.equal(view.id('launcher-settings-update').hidden, true);
    status = { enabled: true, canInstall: true, state: 'downloading', latest: '1.9.3', current: '1.9.2' };
    await view.window.LauncherUpdate.refresh();
    await view.clock.advance(0);
    assert.equal(view.id('launcher-settings-update').hidden, true);
});

test('version retry queues only the failed slot the player confirms', async () => {
    const status = { enabled: true, canInstall: true, state: 'up-to-date',
        failedFolder: '0.1.3-beta.2~2', failedVersion: '0.1.3-beta.2' };
    const view = open({ 'get-settings': { language: 'en', offline: false },
        'get-launcher-update': status, 'check-launcher-update': status, 'retry-launcher-version': true });
    view.window.showMessageBox = async () => 1;
    await view.clock.advance(0);
    view.id('retry-launcher-version').click();
    await view.clock.advance(0);
    const request = view.requests.find(item => item.command === 'retry-launcher-version');
    assert.equal(request.payload.folder, '0.1.3-beta.2~2');
});

test('an older unversioned Stable release is a separate extraction link', async () => {
    const status = { enabled: true, canInstall: true, state: 'up-to-date', channel: 'stable',
        latest: '0.1.2', aheadOfStable: true, stableNeedsExtraction: true };
    const view = open({ 'get-settings': { language: 'en', channel: 'stable', offline: false },
        'get-launcher-update': status, 'check-launcher-update': status });
    await view.clock.advance(0);
    assert.equal(view.id('switch-stable').hidden, false);
    view.id('switch-stable').click();
    await view.clock.advance(0);
    assert.ok(view.requests.some(item => item.command === 'open-launcher-release'));
    assert.equal(view.requests.some(item => item.command === 'request-stable'), false);
});

test('Home keeps a fresh runtime read-only until Play', async () => {
    const view = open({ 'get-show23': { setUp: true, runtimeFresh: true },
        'play-show23': true, 'get-play': { phase: 'idle' } });
    await view.clock.advance(0);
    assert.match(view.id('game-source-notice').textContent, /when you press Play/);
    assert.equal(view.id('play').disabled, false);
    assert.equal(view.id('repair-runtime').hidden, true);
    assert.equal(view.requests.some(item => item.command === 'play-show23'), false);
    view.id('play').click();
    await view.clock.advance(0);
    assert.ok(view.requests.some(item => item.command === 'play-show23'));
});

test('Play displays the broken mod notice while the game is running', async () => {
    const view = open({
        'get-show23': { setUp: true, ready: true },
        'play-show23': true,
        'get-play': { phase: 'playing', modsSkipped: 1, modName: 'Broken', modReason: 'A source is missing.' }
    });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(0);
    assert.equal(view.id('play-mods-skipped').textContent, '1 mod was skipped: Broken — A source is missing.');
    assert.equal(view.id('play-mods-skipped').hidden, false);
    assert.equal(view.id('play-result').hidden, true);
});

test('Play does not report a skipped pack that adds files as a no-op', async () => {
    const view = open({
        'get-show23': { setUp: true, ready: true },
        'play-show23': true,
        'get-play': { phase: 'playing', modsSkipped: 1, modName: 'Adds', modReason: 'Adds 3 new files' }
    });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(0);
    const line = view.id('play-mods-skipped').textContent;
    assert.match(line, /Adds 3 new files/);
    assert.doesNotMatch(line, /replace any game files/);
});

test('Play translates a pack with folder entries or one over the entry limit', async () => {
    for (const [code, values] of [
        ['folderNeedsUpdate', {}],
        ['overlayLimit', { count: '300', used: '4090', limit: '4,096', total: '4,390' }]
    ]) {
        const view = open({
            'get-show23': { setUp: true, ready: true },
            'play-show23': true,
            'get-play': { phase: 'playing', modsSkipped: 1, modName: 'Heads', modCode: code, modValues: values }
        });
        await view.clock.advance(0);
        view.id('play').click();
        await view.clock.advance(0);
        const line = view.id('play-mods-skipped').textContent;
        assert.match(line, /1 mod was skipped: Heads — /);
        assert.ok(line.includes(view.window.LauncherI18n.t('mods.errors.' + code, values)), `${code}: ${line}`);
        if (code === 'folderNeedsUpdate') {
            assert.match(line, /work only with MLB The Show 24 on a Beta engine/);
            assert.equal(line, '1 mod was skipped: Heads — This mod uses folder entries. They work only with MLB The Show 24 on a Beta engine (set-v0.1.8-beta.4 or newer) for now.');
        } else {
            assert.match(line, /4,390 of 4,096 entries/);
        }
    }
});

test('Mods and Play show pack path errors in every language', async () => {
    const codes = ['programFile', 'fileList', 'folderName', 'sourceLocked'];
    const phrases = {
        en: ['program file', 'makes that list', 'folder of the game', "can't be read"],
        fr: ['fichier programme', 'crée cette liste', 'dossier du jeu', 'Impossible de lire'],
        es: ['archivo de programa', 'crea esa lista', 'carpeta del juego', 'No se puede leer'],
        ru: ['файл программы', 'создаёт этот список', 'папка игры', 'Не удалось прочитать']
    };
    const errorValues = { path: 'data/item.bin' };
    const rows = codes.slice(0, 3).map(code => ({
        name: code, enabled: false, error: 'Fallback message', errorCode: code, errorValues
    }));
    const view = open({
        'get-show23': { setUp: true, ready: true },
        'get-mods': { installed: true, mods: rows },
        'play-show23': true,
        'get-play': { phase: 'playing', modsSkipped: 1, modName: 'Pack', modCode: 'sourceLocked', modValues: errorValues }
    });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(0);
    view.id('mods').click();
    await view.clock.advance(0);
    const missing = [];
    for (const [language, expected] of Object.entries(phrases)) {
        const i18n = view.window.LauncherI18n;
        i18n.setLanguage(language);
        await view.window.ModsView.render('show23');
        // Let the next Play status poll render the current language.
        await view.clock.advance(2000);
        const panel = view.id('show23-mods-panel');
        for (const [index, code] of codes.entries()) {
            const translation = i18n.t('mods.errors.' + code, errorValues);
            const shown = index === 3 ? view.id('play-mods-skipped').textContent :
                panel.querySelector(`[data-name="${code}"] .error-text`).textContent;
            if (!translation.includes(expected[index]) || !translation.includes(errorValues.path) ||
                !shown.includes(translation)) missing.push(`${language}/${code}: ${shown}`);
            if (index < 3) {
                assert.ok(panel.querySelector(`[data-name="${code}"] .content-pack-enabled`).disabled,
                    `${code} should be disabled`);
            }
        }
    }
    assert.equal(missing.length, 0, missing.join('\n'));
});

test('mod folder buttons send game and pack identifiers to the native command', async () => {
    const view = open({
        'get-mods': { installed: true, folder: 'Q:\\Fixture\\mods', mods: [{ name: 'Team Jerseys', enabled: true }] },
        'prepare-mods-folder': { success: true }
    });
    await view.clock.advance(0);
    view.id('mods').click();
    await view.clock.advance(0);
    const panel = view.id('show23-mods-panel');
    panel.querySelector('.content-packs-open').click();
    await view.clock.advance(0);
    panel.querySelector('.content-pack-open').click();
    await view.clock.advance(0);
    const calls = view.requests.filter(item => item.command === 'open-folder');
    assert.equal(calls.length, 2);
    assert.deepEqual(JSON.parse(JSON.stringify(calls.map(item => item.payload))), [
        { game: 'show23' },
        { game: 'show23', name: 'Team Jerseys' }
    ]);
});

const rosterSlot = 'ROST0123456789ABCDEF';

test('Roster load guidance explains silent success and Live Roster in every language', async () => {
    const view = await openRosters();
    for (const [language, silent, stock] of [
        ['en', 'No confirmation appears', 'stock roster'],
        ['fr', 'Aucune confirmation', 'effectif d’origine'],
        ['es', 'No aparece ninguna confirmación', 'plantilla original'],
        ['ru', 'Подтверждение не появляется', 'исходным составом']
    ]) {
        view.window.LauncherI18n.setLanguage(language);
        await view.window.ModsView.render('show23');
        const text = view.panel.querySelector('.roster-saves').textContent;
        assert.ok(text.includes(silent), text);
        assert.ok(text.includes(stock), text);
    }
});

async function openRosters(overrides = {}) {
    const view = open({
        'get-games': [
            { key: 'show20', displayName: 'MLB The Show 20', features: { mods: true }, commands: { status: 'get-show20' } },
            { key: 'show23', displayName: 'MLB The Show 23', features: { mods: true }, commands: { status: 'get-show23' } },
            { key: 'show24', displayName: 'MLB The Show 24', features: { mods: true }, commands: { status: 'get-show24' } }
        ],
        'get-mods': (_, { game }) => ({
            installed: true, supported: true, mods: [],
            ...(game === 'show23' ? { rosterSaves: { running: false, saves: [
                { name: rosterSlot, title: 'Fixture Lineup', mtime: 1700000000, size: 1024 }
            ] } } : {})
        }),
        'browse-file': 'Q:\\Fixture\\Roster.zip',
        ...overrides
    }, ['ui/message-box.js']);
    await view.clock.advance(0);
    view.id('mods').click();
    await view.clock.advance(0);
    const panel = view.id('show23-mods-panel');
    return { ...view, panel };
}

test('Roster saves are shown only for tiles with the roster save descriptor', async () => {
    const view = await openRosters();
    assert.match(view.panel.querySelector('.roster-saves').textContent, /Fixture Lineup.*1\.0 KB/s);
    view.id('show20').click();
    await view.clock.advance(0);
    view.id('mods').click();
    await view.clock.advance(0);
    assert.equal(view.id('show20-mods-panel').querySelector('.roster-saves'), null);
});

test('A roster-only tile can open Roster saves without mod packs', async () => {
    const view = await openRosters({
        'get-games': [{ key: 'show23', features: { mods: false, rosterSaves: true } }],
        'get-mods': { modPacks: false, mods: [], rosterSaves: { installed: true, saves: [] } }
    });
    assert.equal(view.id('mods').hidden, false);
    assert.equal(view.panel.querySelector('.content-packs-body').hidden, true);
    assert.match(view.panel.querySelector('.roster-install').textContent, /Install roster save/);
});

test('Roster clash offers cancellation or a new copy and displays the batch summary', async () => {
    const view = await openRosters({
        'install-roster-save': (_, payload) => payload.approvedClashes
            ? { installed: 2, renamed: 1, normalized: 1, skipped: [{ name: rosterSlot, reason: 'publish' }] }
            : { clashes: [rosterSlot] }
    });
    const chooseZip = async () => {
        view.panel.querySelector('.roster-install').click();
        await view.clock.advance(0);
        view.id('message-box').querySelectorAll('button')[1].click();
        await view.clock.advance(0);
    };
    await chooseZip();
    const box = view.id('message-box');
    assert.match(box.textContent, new RegExp(rosterSlot));
    box.querySelectorAll('button')[0].click();
    await view.clock.advance(0);
    const installs = () => view.requests.filter(item => item.command === 'install-roster-save');
    assert.equal(installs().length, 1);
    await chooseZip();
    const copy = box.querySelectorAll('button')[1];
    assert.equal(copy.textContent, 'Install as a new copy');
    copy.click();
    await view.clock.advance(0);
    assert.deepEqual(Array.from(installs().at(-1).payload.approvedClashes), [rosterSlot]);
    assert.match(view.panel.querySelector('.roster-status').textContent, /Installed 2.*renamed 1.*skipped 1/is);
    assert.match(view.panel.querySelector('.roster-status').textContent, /uppercase/i);
    assert.match(view.panel.querySelector('.roster-status').textContent, /could not move/i);
});

async function openSingleActive(overrides = {}) {
    const view = await openRosters({
        'get-mods': { installed: true, supported: true, mods: [], rosterSaves: {
            installed: true, running: false, singleActive: true, saves: [
                { name: rosterSlot, title: 'Current fixture', active: true, size: 1 },
                { name: 'ROST1111111111111111', title: 'Parked fixture', active: false, size: 2 }
            ] } }, ...overrides
    });
    view.id('show24').click();
    await view.clock.advance(0);
    view.id('mods').click();
    await view.clock.advance(0);
    return { ...view, panel: view.id('show24-mods-panel') };
}

test('Show24 roster rows show Active and Inactive and Make active sends the selected slot', async () => {
    const view = await openSingleActive({ 'make-roster-active': { success: true } });
    const rows = view.panel.querySelectorAll('.roster-row');
    assert.match(rows[0].textContent, /Active/);
    assert.match(rows[1].textContent, /Inactive/);
    assert.equal(rows[0].querySelector('.roster-open').textContent, 'Open save folder');
    rows[1].querySelector('.roster-activate').click();
    await view.clock.advance(0);
    const request = view.requests.find(item => item.command === 'make-roster-active');
    assert.equal(request.payload.game, 'show24');
    assert.equal(request.payload.name, 'ROST1111111111111111');
});

test('Show24 install offers activate or keep current and preserves the choice through a clash', async () => {
    const view = await openSingleActive({
        'install-roster-save': (_, payload) => !payload.activation ? { needsChoice: true } :
            !payload.approvedClashes ? { clashes: [rosterSlot] } : { installed: 1, renamed: 1 }
    });
    view.panel.querySelector('.roster-install').click();
    await view.clock.advance(0);
    view.id('message-box').querySelectorAll('button')[1].click();
    await view.clock.advance(0);
    const box = view.id('message-box');
    assert.match(box.textContent, /Make it active/);
    assert.match(box.textContent, /Keep the current one active/);
    box.querySelectorAll('button')[2].click();
    await view.clock.advance(0);
    box.querySelectorAll('button')[1].click();
    await view.clock.advance(0);
    const request = view.requests.filter(item => item.command === 'install-roster-save').at(-1);
    assert.equal(request.payload.activation, 'inactive');
    assert.deepEqual(Array.from(request.payload.approvedClashes), [rosterSlot]);
});

test('Show24 blocks Make active during Play and inactive export identifies its folder', async () => {
    const view = await openSingleActive({
        'get-mods': { installed: true, supported: true, mods: [], rosterSaves: {
            running: true, singleActive: true, saves: [{ name: rosterSlot, title: 'Inactive fixture', active: false }]
        } },
        'browse-roster-export': { success: true, path: 'Q:\\Fixture\\save.zip' },
        'export-roster-save': { success: true }
    });
    view.panel.querySelector('.roster-activate').click();
    await view.clock.advance(0);
    assert.match(view.panel.querySelector('.roster-status').textContent, /Close the game/);
    assert.ok(!view.requests.some(item => item.command === 'make-roster-active'));
    view.panel.querySelector('.roster-export').click();
    await view.clock.advance(0);
    assert.equal(view.requests.find(item => item.command === 'export-roster-save').payload.inactive, true);
});

test('Roster removal reports when Play blocks it', async () => {
    const view = await openRosters({ 'remove-roster-save': { error: 'playing' } });
    view.panel.querySelector('.roster-remove').click();
    await view.clock.advance(0);
    const box = view.id('message-box');
    assert.match(box.textContent, /Recycle Bin/);
    box.querySelectorAll('button')[1].click();
    await view.clock.advance(0);
    assert.match(view.panel.querySelector('.roster-status').textContent, /close the game.*removing/i);
});

test('Roster removal names a folder path too long for the Recycle Bin in every language', async () => {
    const view = await openRosters({ 'remove-roster-save': { error: 'pathTooLong' } });
    for (const [language, text] of [
        ['en', /path is too long for the Recycle Bin.*shorter folder/],
        ['fr', /trop long pour la Corbeille.*plus court/],
        ['es', /demasiado larga para la Papelera.*más corta/],
        ['ru', /слишком длинный для Корзины.*более коротким/]
    ]) {
        view.window.LauncherI18n.setLanguage(language);
        await view.window.ModsView.render('show23');
        view.panel.querySelector('.roster-remove').click();
        await view.clock.advance(0);
        view.id('message-box').querySelectorAll('button')[1].click();
        await view.clock.advance(0);
        const status = view.panel.querySelector('.roster-status');
        assert.match(status.textContent, text);
        assert.ok(status.classList.contains('error-text'));
    }
});

test('An incomplete roster offers only confirmed removal', async () => {
    const view = await openRosters({
        'get-mods': { installed: true, supported: true, mods: [], rosterSaves: { running: false, saves: [
            { name: rosterSlot, title: rosterSlot, size: 15, incomplete: true }
        ] } },
        'remove-roster-save': { success: true }
    });
    const row = view.panel.querySelector('.roster-row');
    assert.match(row.textContent, /Incomplete/);
    assert.equal(row.querySelector('.roster-open'), null);
    assert.equal(row.querySelector('.roster-export'), null);
    row.querySelector('.roster-remove').click();
    await view.clock.advance(0);
    assert.match(view.id('message-box').textContent, /Recycle Bin/);
    assert.equal(view.requests.filter(item => item.command === 'remove-roster-save').length, 0);
    view.id('message-box').querySelectorAll('button')[1].click();
    await view.clock.advance(0);
    assert.equal(view.requests.find(item => item.command === 'remove-roster-save').payload.name, rosterSlot);
});

test('Roster instructions are available in English, French, Spanish and Russian', async () => {
    const view = await openRosters();
    for (const [language, title, load, repeat, refresh] of [
        ['en', 'Roster saves', 'File Management', 'each session', 'reopen Saved Rosters'],
        ['fr', 'Sauvegardes d’effectifs', 'Gestion des fichiers', 'chaque session', 'rouvrez Effectifs sauvegardés'],
        ['es', 'Plantillas guardadas', 'Gestión de archivos', 'cada sesión', 'vuelve a abrir Plantillas guardadas'],
        ['ru', 'Сохранённые составы', 'Управление файлами', 'в каждом сеансе', 'снова откройте Сохранённые составы']
    ]) {
        view.window.LauncherI18n.setLanguage(language);
        await view.window.ModsView.render('show23');
        const section = view.panel.querySelector('.roster-saves');
        for (const text of [title, load, repeat, refresh]) assert.ok(section.textContent.includes(text), text);
    }
});

test('Home explains a confirmed fallback when a version record could not be written', async () => {
    const view = open({ 'get-startup': { notices: 'fallback-write\n' } });
    await view.clock.advance(0);
    assert.match(view.id('startup-notice').textContent, /previous confirmed version/);
    assert.match(view.id('startup-notice').textContent, /waiting to save/);
});

test('Update banner explains a choice queued at the pointer deadline', async () => {
    const view = open();
    await view.clock.advance(0);
    const offer = view.window.LauncherUpdate.barFor({
        enabled: true, state: 'ready', readyVersion: '0.1.3', requestDeferred: true
    });
    assert.match(offer.text, /choice is queued for the next start/);
    assert.equal(offer.action, view.window.LauncherI18n.t('launcherUpdate.restartNow'));
    assert.equal(offer.failed, false);
});


test('Roster export names unexpected files as plain text', async () => {
    const name = 'ROST0123456789ABCDEF/<img onerror=alert(1)>.txt';
    const view = await openRosters({
        'browse-roster-export': { success: true, path: 'Q:/Fixture/save.zip' },
        'export-roster-save': { success: false, error: 'unexpected:' + name }
    });
    view.panel.querySelector('.roster-export').click();
    await view.clock.advance(0);
    const status = view.panel.querySelector('.roster-status');
    assert.ok(status.textContent.includes(name));
    assert.match(status.textContent, /Unexpected roster file/);
    assert.equal(status.querySelector('img'), null);
});

const rosterJournalPath = 'Q:\\Fixture\\saves\\.roster-orphan';
const rosterBackupPath = 'Q:\\Fixture\\saves\\.roster-orphan-0123456789abcdef-ROST0123456789ABCDEF';

function journalRosters(code, overrides = {}) {
    return openRosters({
        'get-mods': { installed: true, supported: true, mods: [], rosterSaves: {
            installed: true, running: false, error: code + rosterJournalPath + '|' + rosterBackupPath, saves: []
        } },
        ...overrides
    });
}

test('A refused roster recovery names its journal and backup and restores only after confirmation', async () => {
    const view = await journalRosters('journal-restore:', { 'restore-roster-backup': { success: true } });
    const section = view.panel.querySelector('.roster-saves');
    assert.ok(section.textContent.includes(rosterJournalPath), section.textContent);
    assert.ok(section.textContent.includes(rosterBackupPath), section.textContent);
    assert.match(section.textContent, /new save is missing/);
    const restore = view.panel.querySelector('.roster-restore');
    assert.equal(restore.textContent, 'Restore backup and discard journal');
    const restores = () => view.requests.filter(item => item.command === 'restore-roster-backup');
    restore.click();
    await view.clock.advance(0);
    const box = view.id('message-box');
    assert.ok(box.textContent.includes(rosterJournalPath) && box.textContent.includes(rosterBackupPath), box.textContent);
    assert.match(box.textContent, /Nothing else is changed/);
    box.querySelectorAll('button')[0].click();
    await view.clock.advance(0);
    assert.equal(restores().length, 0);
    view.panel.querySelector('.roster-restore').click();
    await view.clock.advance(0);
    view.id('message-box').querySelectorAll('button')[1].click();
    await view.clock.advance(0);
    assert.equal(restores().length, 1);
    assert.equal(restores()[0].payload.journal, rosterJournalPath);
    assert.equal(restores()[0].payload.game, 'show23');
    assert.match(view.panel.querySelector('.roster-status').textContent, /Restored the roster metadata backup/);
});

test('A refused roster recovery without a way out names the files and offers no restore', async () => {
    const view = await journalRosters('journal:');
    const section = view.panel.querySelector('.roster-saves');
    assert.ok(section.textContent.includes(rosterJournalPath) && section.textContent.includes(rosterBackupPath));
    assert.match(section.textContent, /roster changes are paused/);
    assert.equal(view.panel.querySelector('.roster-restore'), null);

    const damaged = await openRosters({
        'get-mods': { installed: true, supported: true, mods: [], rosterSaves: {
            installed: true, running: false, error: 'journal:' + rosterJournalPath + '|', saves: []
        } }
    });
    assert.match(damaged.panel.querySelector('.roster-saves').textContent, /journal .*\.roster-orphan is damaged/);
    assert.equal(damaged.panel.querySelector('.roster-restore'), null);
});

test('A failed roster action reports the journal and refreshes the listing for the way out', async () => {
    const view = await openRosters({
        'remove-roster-save': { error: 'journal-restore:' + rosterJournalPath + '|' + rosterBackupPath }
    });
    view.panel.querySelector('.roster-remove').click();
    await view.clock.advance(0);
    view.id('message-box').querySelectorAll('button')[1].click();
    await view.clock.advance(0);
    const status = view.panel.querySelector('.roster-status').textContent;
    assert.ok(status.includes(rosterJournalPath) && status.includes(rosterBackupPath), status);
});

test('Roster recovery messages name the journal and backup in English, French, Spanish and Russian', async () => {
    const view = await journalRosters('journal-restore:');
    for (const [language, button] of [
        ['en', 'Restore backup and discard journal'],
        ['fr', 'Restaurer la sauvegarde et supprimer le journal'],
        ['es', 'Restaurar la copia y descartar el registro'],
        ['ru', 'Восстановить копию и удалить журнал']
    ]) {
        view.window.LauncherI18n.setLanguage(language);
        await view.window.ModsView.render('show23');
        const section = view.panel.querySelector('.roster-saves');
        assert.ok(section.textContent.includes(rosterJournalPath), language);
        assert.ok(section.textContent.includes(rosterBackupPath), language);
        assert.equal(view.panel.querySelector('.roster-restore').textContent, button);
        for (const key of ['journal', 'journalRestore', 'journalPublish', 'journalDamaged'])
            assert.notEqual(view.window.LauncherI18n.t('rosters.errors.' + key), 'rosters.errors.' + key, language + key);
        for (const key of ['restoreTitle', 'restoreBody', 'restored', 'backupKept', 'openFolder'])
            assert.notEqual(view.window.LauncherI18n.t('rosters.' + key), 'rosters.' + key, language + key);
    }
    view.window.LauncherI18n.setLanguage('en');
});

test('A roster metadata backup the Recycle Bin refused is reported as a notice', async () => {
    const view = await openRosters({
        'get-mods': { installed: true, supported: true, mods: [], rosterSaves: {
            installed: true, running: false, notice: 'backup-kept:' + rosterBackupPath, saves: []
        } }
    });
    const notice = view.panel.querySelector('.roster-notice');
    assert.ok(notice.textContent.includes(rosterBackupPath), notice.textContent);
    assert.match(notice.textContent, /Recycle Bin, so it was kept/);
    assert.equal(view.panel.querySelector('.roster-saves .error-text'), null);
});

test('A refused roster recovery names a pending publish record in every language', async () => {
    const publish = 'Q:\\Fixture\\saves\\.roster-publish';
    const view = await openRosters({
        'get-mods': { installed: true, supported: true, mods: [], rosterSaves: {
            installed: true, running: false, saves: [],
            error: 'journal:' + rosterJournalPath + '|' + rosterBackupPath + '|' + publish
        } }
    });
    for (const [language, word] of [['en', 'publish record'], ['fr', 'publication'], ['es', 'publicación'], ['ru', 'публикации']]) {
        view.window.LauncherI18n.setLanguage(language);
        await view.window.ModsView.render('show23');
        const text = view.panel.querySelector('.roster-saves').textContent;
        for (const name of [rosterJournalPath, rosterBackupPath, publish, word]) assert.ok(text.includes(name), language + ' ' + name);
        assert.equal(view.panel.querySelector('.roster-restore'), null);
    }
    view.window.LauncherI18n.setLanguage('en');
});
