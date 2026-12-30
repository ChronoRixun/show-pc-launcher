const assert = require('node:assert/strict');
const { page, test } = require('./harness');

const preview = {
    key: 'show26', displayName: 'MLB The Show 26', titleId: 'PPSA30630', playableVersion: '01.018.000',
    state: 'notSetUp', features: { preview: true, versus: false, runtimeChannel: true },
    commands: {
        status: 'get-show26', setup: 'setup-show26', setupStatus: 'get-show26-setup',
        cancelSetup: 'cancel-show26-setup',
        play: 'play-show26', playStatus: 'get-show26-play', stopPlay: 'stop-show26-play',
        verify: 'verify-show26', verifyStatus: 'get-show26-verify',
        cards: 'fetch-show26-cards', cardsStatus: 'get-show26-cards', cancelCards: 'cancel-show26-cards'
    }
};

function open(status = {}, replies = {}, games = [preview]) {
    const requests = [];
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/launcher-update.js', 'app/game-channel-view.js', 'app/main.js'],
        backend: { handle(command, payload) {
            requests.push({ command, payload });
            if (command in replies) return typeof replies[command] === 'function' ? replies[command](payload) : replies[command];
            return ({
                'get-games': games,
                'get-settings': { language: 'en', playerName: 'Player' },
                'get-show26': status,
                'get-show26-play': { phase: 'idle' },
                'get-launcher-update': { enabled: false }
            })[command] ?? null;
        } }
    });
    return { ...view, id: name => view.document.getElementById(name), requests };
}

test('Show 26 render settings explain unavailable sizes on an old package', async () => {
    const view = open({ ready: true }, {
        'get-show26-render-size': { value: 'full', sizes: ['full', '1080p'], experimental: [] }
    });
    await view.clock.advance(0);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    const select = view.id('show26-render-size');
    assert.equal(select.value, 'full');
    assert.deepEqual(Array.from(select.options, option => [option.value, option.disabled]),
        [['full', false], ['1080p', false], ['900p', true], ['720p', true]]);
    assert.match(view.id('show26-render-needs').textContent, /Needs MLB The Show 26 0\.1\.9 or newer/);
    assert.equal(view.id('show26-render-needs').hidden, false);
});

test('Show 26 render settings refresh after a package switch and prepare 720p before Play', async () => {
    let result = { value: 'full', sizes: ['full', '1080p'] };
    const view = open({ ready: true }, {
        'get-show26-render-size': () => result,
        'set-show26-render-size': ({ value }) => {
            assert.equal(value, '720p');
            result = { ...result, pending: value, phase: 'preparing', blocked: true };
            return result;
        }
    });
    await view.clock.advance(0);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    const select = view.id('show26-render-size');
    assert.equal(select.options[3].disabled, true);
    assert.equal(view.requests.find(({ command }) => command === 'get-show26-render-size').payload.refresh, true);
    result = { ...result, sizes: ['full', '1080p', '900p', '720p'], experimental: ['900p', '720p'] };
    await view.clock.advance(500);
    assert.equal(select.disabled, false);
    assert.equal(select.options[3].disabled, false);
    assert.match(select.options[3].textContent, /720p \(experimental\)/);
    select.value = '720p';
    select.dispatchEvent(new view.window.Event('change'));
    await view.clock.advance(0);
    assert.equal(select.disabled, true);
    assert.match(view.id('show26-render-result').textContent, /Preparing MLB The Show 26/);
    result = { ...result, pending: '', phase: '', blocked: false, value: '720p' };
    await view.clock.advance(500);
    assert.equal(select.disabled, false);
    assert.equal(select.value, '720p');
    assert.equal(view.requests.some(({ command }) => command === 'play-show26'), false);
});

test('Show 26 explains every render size lock in all four languages', async () => {
    for (const language of ['en', 'fr', 'es', 'ru']) {
        let result = null;
        const view = open({ ready: true }, {
            'get-settings': { language },
            'get-show26-render-size': () => result
        });
        await view.clock.advance(0);
        view.id('game-settings-open').click();
        await view.clock.advance(0);
        const select = view.id('show26-render-size');
        const status = view.id('show26-render-result');
        assert.equal(select.disabled, true);
        assert.equal(status.textContent, view.window.LauncherI18n.t('show26Render.checking'));
        for (const reason of ['running', 'preparing', 'checking', 'unavailable', 'setupRequired', 'launcherStarting', 'noSizes']) {
            result = { value: 'full', blocked: true, reason, sizes: ['full'] };
            await view.clock.advance(500);
            assert.equal(select.disabled, true);
            const key = 'show26Render.' + reason;
            assert.notEqual(status.textContent, key);
            assert.equal(status.textContent, view.window.LauncherI18n.t(key));
            assert.equal(status.hidden, false);
        }
    }
});

test('Show 26 protects prepared legacy runs that have no save carry-over', async () => {
    const view = open({ ready: true }, {
        'get-show26-render-size': { value: 'full', sizes: ['full', '1080p'], blocked: true, needsCarryUpdate: true }
    });
    await view.clock.advance(0);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    assert.equal(view.id('show26-render-size').disabled, true);
    assert.equal(view.id('show26-render-needs').textContent, 'Update MLB The Show 26 to change the render size');
    for (const language of ['en', 'es', 'fr', 'ru']) {
        view.window.LauncherI18n.setLanguage(language);
        for (const key of ['label', 'full', 'help', 'experimental', 'needs', 'needsCarry', 'checking', 'running', 'preparing', 'failed']) {
            assert.notEqual(view.window.LauncherI18n.t('show26Render.' + key), 'show26Render.' + key);
        }
    }
});

test('show26 can Continue with app0 alone and can choose a trusted package under Advanced', async () => {
    const picks = ['Q:\\Dump app0', 'R:\\Preview'];
    const view = open({}, {
        'browse-folder': () => picks.shift(),
        'setup-show26': { busy: false, step: 3, message: 'Prepare failed: eboot.bin SHA-256 does not match the supported dump' }
    });
    await view.clock.advance(0);
    view.id('setup-open').click();
    assert.equal(view.id('show26-setup-picker').hidden, false);
    assert.equal(view.id('setup-picker').hidden, true);
    assert.equal(view.id('show26-advanced').open || false, false);
    assert.match(view.id('show26-dump-help').textContent, /PPSA30630.*01\.018\.000/);
    view.id('show26-dump-pick').click();
    await view.clock.advance(0);
    assert.equal(view.id('show26-setup-start').disabled, false);
    view.id('show26-advanced').open = true;
    assert.equal(view.id('show26-runtime-pick').textContent, 'Choose package folder');
    view.id('show26-runtime-pick').click();
    await view.clock.advance(0);
    view.id('show26-setup-start').click();
    await view.clock.advance(0);
    const setup = view.requests.find(({ command }) => command === 'setup-show26');
    assert.equal(setup.payload.dump, 'Q:\\Dump app0');
    assert.equal(setup.payload.runtime, 'R:\\Preview');
    assert.equal(view.id('setup-title').textContent, 'Set up stopped');
    assert.equal(view.id('setup-status').textContent, 'The game could not be prepared');
    assert.match(view.id('setup-stop-note').textContent, /eboot\.bin SHA-256/);
    assert.equal(view.id('copy-setup').hidden, false);
    assert.equal(view.id('setup-edit').hidden, false);
    assert.equal(view.id('setup-retry').hidden, false);
    assert.equal(view.requests.some(({ command }) => command === 'fetch-show26-cards'), false);
});

test('Show 26 Setup takes a typed or pasted app0 folder like the folder picker', async () => {
    const view = open({}, { 'setup-show26': { busy: false, step: 3 } });
    await view.clock.advance(0);
    view.id('setup-open').click();
    const field = view.id('show26-dump-path');
    assert.equal(field.hasAttribute('readonly'), false);
    field.value = 'S:\\Typed app0';
    field.dispatchEvent(new view.window.Event('change'));
    await view.clock.advance(0);
    assert.equal(view.id('show26-setup-start').disabled, false);
    assert.equal(view.requests.some(({ command }) => command === 'browse-folder'), false);
    // Enter applies a pasted path the same way, and an empty field keeps the recorded folder.
    field.focus();
    field.value = 'T:\\Pasted app0';
    field.dispatchEvent(new view.window.KeyboardEvent('keydown', { key: 'Enter' }));
    await view.clock.advance(0);
    assert.equal(field.value, 'T:\\Pasted app0');
    field.value = '';
    field.dispatchEvent(new view.window.Event('change'));
    await view.clock.advance(0);
    assert.equal(field.value, 'T:\\Pasted app0');
    view.id('show26-setup-start').click();
    await view.clock.advance(0);
    const setup = view.requests.find(({ command }) => command === 'setup-show26');
    assert.equal(setup.payload.dump, 'T:\\Pasted app0');
});

test('Show 26 setup warns about a data folder path too long for Prepare', async () => {
    const path = 'D:\\Show PC';
    for (const language of ['en', 'fr', 'es', 'ru']) {
        const view = open({ deepFolder: { path, length: 105, limit: 80 } }, { 'get-settings': { language } });
        await view.clock.advance(0);
        view.id('setup-open').click();
        const warning = view.id('show26-deep-folder');
        assert.equal(warning.hidden, false);
        assert.equal(warning.textContent,
            view.window.LauncherI18n.t('show26.deepFolder', { path }));
        assert.ok(warning.textContent.includes(path), warning.textContent);
        assert.ok(!warning.textContent.includes('105'), warning.textContent);
        assert.ok(warning.textContent.includes('C:\\show-pc'), warning.textContent);
        // The warning does not stop Set up: choosing a dump still enables Continue.
        const field = view.id('show26-dump-path');
        field.value = 'Q:\\Dump app0';
        field.dispatchEvent(new view.window.Event('change'));
        await view.clock.advance(0);
        assert.equal(view.id('show26-setup-start').disabled, false);
        assert.equal(warning.hidden, false);
    }
    const short = open({}, {});
    await short.clock.advance(0);
    short.id('setup-open').click();
    assert.equal(short.id('show26-deep-folder').hidden, true);
    assert.equal(short.id('show26-deep-folder').textContent, '');
});

test('show26 setup shows and copies accepted metadata in receipt order', async () => {
    const acceptances = [
        'accepted: sce_sys/param.json differs only in pubtools',
        'accepted: sce_sys/playgo-chunk.dat differs only in the SDK stamp'
    ];
    const view = open({ sourcePath: 'Q:\\app0' }, {
        'setup-show26': { busy: true, step: 3 },
        'get-show26-setup': { busy: false, succeeded: true, step: 5, metadataAcceptances: acceptances }
    });
    await view.clock.advance(0);
    view.id('setup-open').click();
    view.id('show26-setup-start').click();
    await view.clock.advance(200);
    view.id('copy-setup').click();
    await view.clock.advance(0);
    assert.equal(view.requests.find(({ command }) => command === 'copy-to-clipboard').payload.text, acceptances.join('\n'));
    assert.equal(view.id('setup-metadata').hidden, false);
    assert.deepEqual([...view.id('setup-metadata-lines').children].map(row => row.textContent), acceptances);
});

for (const language of ['en', 'es']) {
    test('show26 setup explains the saved app0 and damaged selection in ' + language, async () => {
        const path = 'Q:\\Juegos & más\\<b>app0</b>';
        const other = language === 'en'
            ? `Set up uses the PS5 app0 folder chosen the first time: ${path}. Put your game files back in that folder, then choose Set up again.`
            : `La configuración usa la carpeta app0 de PS5 que elegiste la primera vez: ${path}. Vuelve a poner los archivos del juego en esa carpeta y elige «Volver a configurar».`;
        const damaged = language === 'en'
            ? "The launcher's Show 26 setup record could not be read. Choose Set up again; if this keeps happening, save logs for support."
            : 'No se pudo leer el registro de configuración de Show 26 que guardó el iniciador. Elige «Volver a configurar». Si el problema persiste, elige «Guardar registros» en Soporte.';
        for (const [fields, expected] of [
            [{ code: 'show26.otherApp0', path }, other],
            [{ code: 'show26.selectionDamaged' }, damaged],
            [{}, 'Original message']
        ]) {
            const view = open({ sourcePath: 'R:\\app0' }, {
                'get-settings': { language },
                'setup-show26': { busy: true, step: 0 },
                'get-show26-setup': { busy: false, step: 0, message: 'Original message', ...fields }
            });
            await view.clock.advance(0);
            view.id('setup-open').click();
            view.id('show26-setup-start').click();
            await view.clock.advance(200);
            const note = view.id('setup-stop-note');
            assert.equal(note.hidden, false);
            assert.equal(note.textContent, expected);
            assert.equal(note.children.length, 0);
        }
    });
}

test('Show 26 names the folder with game files in it wherever Prepare or Play is refused, in all four languages', async () => {
    const path = 'Q:\\Juegos & más\\<b>show-pc</b>\\run\\app0\\PS5';
    const held = { message: 'Original message', code: 'show26.gameFilesInside', path };
    for (const [language, expected] of [
        ['en', `This folder should only be a link to your game, but it has files in it: ${path}. They may be your original game files, so nothing was changed. Move them back into the folder of the same name in your game folder, then try again.`],
        ['fr', `Ce dossier devrait être un simple lien vers votre jeu, mais il contient des fichiers : ${path}. Ce sont peut-être les fichiers d’origine de votre jeu, donc rien n’a été modifié. Remettez-les dans le dossier du même nom dans le dossier de votre jeu, puis réessayez.`],
        ['es', `Esta carpeta debería ser solo un enlace a tu juego, pero contiene archivos: ${path}. Pueden ser los archivos originales de tu juego, así que no se ha cambiado nada. Muévelos de vuelta a la carpeta del mismo nombre dentro de la carpeta de tu juego e inténtalo de nuevo.`],
        ['ru', `Эта папка должна быть только ссылкой на вашу игру, но в ней есть файлы: ${path}. Возможно, это исходные файлы вашей игры, поэтому ничего не изменено. Переместите их обратно в папку с тем же именем в папке игры и повторите попытку.`]
    ]) {
        const settings = { 'get-settings': { language, playerName: 'Player' } };
        const setup = open({ sourcePath: 'R:\\app0' }, { ...settings,
            'setup-show26': { busy: true, step: 0 }, 'get-show26-setup': { busy: false, step: 0, ...held } });
        await setup.clock.advance(0);
        setup.id('setup-open').click();
        setup.id('show26-setup-start').click();
        await setup.clock.advance(200);
        assert.equal(setup.id('setup-stop-note').textContent, expected);
        assert.equal(setup.id('setup-stop-note').children.length, 0);

        const ready = { ready: true, setUp: true, version: '01.018.000', runtimeVersion: '0.1.18',
            cardContent: { catalogue: true, pictures: 1, import: { cards: 3, date: '2026-12-01', changed: true } } };
        const view = open(ready, { ...settings,
            'play-show26': true, 'get-show26-play': { phase: 'idle', result: held.code, ...held },
            'fetch-show26-cards': { busy: true }, 'get-show26-cards': { busy: false, result: 'failed', ...held },
            'get-show26-render-size': { value: 'full', sizes: ['full', '1080p'], ...held },
            // Update and Restore previous report through the channel.
            'get-game-channel': { game: 'show26', phase: 'error', error: held.message, code: held.code, path }
        });
        await view.clock.advance(0);
        view.id('play').click();
        await view.clock.advance(0);
        assert.equal(view.id('play-result').hidden, false);
        assert.equal(view.id('play-result-text').textContent, expected);
        view.id('show26-fetch-cards').click();
        await view.clock.advance(300);
        assert.equal(view.id('show26-cards-result').textContent.slice(-expected.length), expected);
        view.id('game-settings-open').click();
        await view.clock.advance(0);
        assert.equal(view.id('show26-render-result').textContent, expected);
        assert.equal(view.id('game-channel-status-show26').textContent, expected);
    }
});

test('show26 setup failure opens Support with Show 26 selected', async () => {
    const view = open({ sourcePath: 'Q:\\app0' }, {
        'setup-show26': { busy: false, step: 0, message: 'Fixture check failed' }
    });
    await view.clock.advance(0);
    view.id('setup-open').click();
    view.id('show26-setup-start').click();
    await view.clock.advance(0);
    const link = view.id('setup-save-logs');
    assert.ok(link && !link.hidden, 'the failed check offers a Support button');
    link.focus();
    assert.ok(link === view.document.activeElement, 'the button can take keyboard focus');
    link.click();
    await view.clock.advance(0);
    assert.equal(view.id('support-page').hidden, false);
    assert.equal(view.id('support-logs-game').value, 'show26');
});

test('show26 update shows the localized setup error in Settings', async () => {
    const view = open({}, {
        'get-settings': { language: 'es' },
        'get-game-channel': { game: 'show26', phase: 'error', error: 'Original message', code: 'show26.selectionDamaged' }
    });
    await view.clock.advance(0);
    assert.match(view.id('game-channel-status-show26').textContent, /«Volver a configurar».*«Guardar registros»/);
});

test('show26 setup copies full mismatch hashes and accepted lines from a refused Prepare', async () => {
    const accepted = 'accepted: sce_sys/param.json differs only in pubtools';
    const message = 'Prepare failed: eboot.bin SHA-256 does not match the supported dump';
    const details = 'eboot.bin: expected SHA-256 ' + 'a'.repeat(64) + ', found SHA-256 ' + 'b'.repeat(64);
    const view = open({ sourcePath: 'Q:\\app0' }, {
        'setup-show26': { busy: false, succeeded: false, step: 3, message, prepareDetails: details, metadataAcceptances: [accepted] }
    });
    await view.clock.advance(0);
    view.id('setup-open').click();
    view.id('show26-setup-start').click();
    await view.clock.advance(0);
    assert.equal(view.id('setup-stop-note').textContent, message);
    view.id('copy-setup').click();
    await view.clock.advance(0);
    assert.equal(view.requests.find(({ command }) => command === 'copy-to-clipboard').payload.text,
        ['The game could not be prepared', message, details, accepted].join('\n'));
});

test('show26 setup scrubs profile paths in the message, fallback log tail and log location it copies', async () => {
    const profile = 'C:' + '\\Users\\Fixture Person';
    const otherProfile = 'd:' + '/uSeRs/' + 'Other Person';
    const message = 'Prepare failed: ' + profile + '\\Games\\app0';
    const log = profile + '\\AppData\\launcher\\prepare.log';
    const extended = '\\\\?\\' + profile + '\\Games';
    const escaped = otherProfile.replaceAll('/', '\\\\') + '\\\\dump';
    const hash = 'c'.repeat(64);
    const view = open({ sourcePath: 'Q:\\app0' }, {
        'setup-show26': { busy: false, succeeded: false, step: 3, message, log,
            prepareDetails: ['Found SHA-256 ' + hash, 'Input: ' + otherProfile + '/dump/eboot.bin',
                'Profile: "' + profile + '"', 'Extended: ' + extended, 'Escaped: ' + escaped].join('\n') }
    });
    await view.clock.advance(0);
    view.id('setup-open').click();
    view.id('show26-setup-start').click();
    await view.clock.advance(0);
    view.id('copy-setup').click();
    await view.clock.advance(0);
    assert.equal(view.requests.find(({ command }) => command === 'copy-to-clipboard').payload.text,
        ['The game could not be prepared', 'Prepare failed: %USERPROFILE%\\Games\\app0',
            'Found SHA-256 ' + hash, 'Input: %USERPROFILE%/dump/eboot.bin',
            'Profile: "%USERPROFILE%"', 'Extended: %USERPROFILE%\\Games', 'Escaped: %USERPROFILE%\\\\dump',
            '%USERPROFILE%\\AppData\\launcher\\prepare.log'].join('\n'));
});

test('show26 Play displays localized pipeline advice alongside the original failure', async () => {
    const message = 'Play failed: side a exited with code 7. See synthetic run logs.';
    const log = 'D:\\Launcher Data\\logs\\show26\\request.log';
    const typed = 'localPipelineManifestUnreadable';
    const ready = { ready: true, setUp: true, version: '01.018.000', runtimeVersion: '0.1.9' };
    for (const [language, advice, label] of [
        ['en', 'The graphics cache of MLB The Show 26 is damaged', 'Rebuild the graphics cache'],
        ['fr', 'Le cache graphique de MLB The Show 26 est endommagé', 'Recréer le cache graphique'],
        ['es', 'La caché gráfica de MLB The Show 26 está dañada', 'Volver a crear la caché gráfica'],
        ['ru', 'Графический кэш MLB The Show 26 повреждён', 'Создать графический кэш заново']
    ]) {
        for (const [button, mode] of [['play', 'online'], ['show26-play-offline', 'offline']]) {
            const view = open(ready, {
                'get-settings': { language },
                'play-show26': true,
                'get-show26-play': { phase: 'idle', result: typed, message, log }
            });
            await view.clock.advance(0);
            view.id(button).click();
            await view.clock.advance(0);
            const text = view.id('play-result-text').textContent;
            assert.ok(text.startsWith(advice), language);
            assert.equal(view.id('play-result-cache').hidden, false, language);
            assert.equal(view.id('show26-cache-now').textContent, label);
            assert.ok(text.endsWith(message), language);
            assert.equal(view.id('play-result-log').textContent, log);
            assert.deepEqual(view.requests.filter(({ command }) => command === 'play-show26')
                .map(({ payload }) => payload.mode), [mode]);
        }
    }
    const view = open(ready, {
        'play-show26': true,
        'get-show26-play': { phase: 'idle', message, log }
    });
    await view.clock.advance(0);
    view.id('play').click();
    await view.clock.advance(0);
    assert.equal(view.id('play-result-text').textContent, message);
    assert.equal(view.id('play-result-log').textContent, log);
    assert.equal(view.id('play-result-cache').hidden, true);
});

test('Show 26 rebuilds the graphics cache after a failed start and from Settings', async () => {
    const ready = { ready: true, setUp: true, version: '01.018.000', runtimeVersion: '0.1.18-beta.5' };
    let answer = '';
    let calls = 0;
    const view = open(ready, {
        'play-show26': true,
        'get-show26-play': { phase: 'idle', result: 'localPipelineManifestUnreadable', message: 'Play failed: side a exited with code 1.', log: 'x' },
        'rebuild-show26-cache': () => { calls = 0; return true; },
        'get-show26-cache': () => ({ busy: ++calls < 3, result: calls < 3 ? '' : answer })
    });
    const settle = async () => { for (let i = 0; i < 6; i++) await view.clock.advance(100); };
    await settle();
    view.id('play').click();
    await settle();
    assert.equal(view.id('play-result').hidden, false);
    view.id('show26-cache-now').click();
    assert.equal(view.id('show26-cache-now').disabled, true);
    await settle();
    assert.equal(view.id('play-result').hidden, true);
    assert.equal(view.id('show26-cache-now').disabled, false);
    view.id('game-settings-open').click();
    await settle();
    assert.equal(view.id('show26-cache-row').hidden, false);
    for (const [code, text] of [['', /^Done\. Press Play/], ['none', /no graphics cache to rebuild/], ['playing', /^Close MLB The Show 26 first/],
        ['failed', /Nothing was changed/], ['something', /Nothing was changed/]]) {
        answer = code;
        view.id('show26-cache-rebuild').click();
        await settle();
        assert.match(view.id('show26-cache-result').textContent, text);
    }
    assert.equal(view.requests.filter(({ command }) => command === 'rebuild-show26-cache').length, 6);
});

test('show26 Play localizes the file warning alongside the original failure and support log', async () => {
    const ready = { ready: true, setUp: true, version: '01.018.000' };
    const message = 'Play failed: side a exited with code 7. See synthetic run logs.';
    const log = 'D:\\Launcher Data\\logs\\show26\\request.log';
    for (const [language, drive, retry] of [
        ['en', 'Check that the drive is connected', 'press Play again'],
        ['fr', 'Vérifiez que le disque est connecté', 'appuyez de nouveau sur Jouer'],
        ['es', 'Comprueba que la unidad esté conectada', 'vuelve a pulsar Jugar'],
        ['ru', 'Проверьте, подключён ли диск', 'снова нажмите «Играть»']
    ]) {
        const view = open(ready, {
            'get-settings': { language },
            'play-show26': true,
            'get-show26-play': { phase: 'idle', warning: 'show26GameFiles', message, log }
        });
        await view.clock.advance(0);
        view.id('play').click();
        await view.clock.advance(0);
        const warning = view.id('play-file-warning');
        assert.equal(warning.hidden, false, language);
        assert.ok(warning.textContent.includes(drive), language);
        assert.ok(warning.textContent.includes('PS5 app0'), language);
        assert.ok(warning.textContent.includes(retry), language);
        assert.equal(view.id('play-result-text').textContent, message, language);
        assert.equal(view.id('play-result-log').textContent, log, language);
    }
});

test('show26 Play follows the file warning while active and clears it on a new, refused or stopped Play', async () => {
    const ready = { ready: true, setUp: true, version: '01.018.000' };
    const warned = { phase: 'playing', busy: true, warning: 'show26GameFiles' };
    let reply = { phase: 'idle' };
    let accepted = true;
    const view = open(ready, {
        'play-show26': () => accepted,
        'get-show26-play': () => reply,
        'stop-show26-play': () => {
            reply = { ...warned, phase: 'stopping' };
            return true;
        }
    });
    await view.clock.advance(0);
    const warning = view.id('play-file-warning');
    const play = view.id('play');
    reply = { phase: 'preparing', busy: true };
    play.click();
    await view.clock.advance(0);
    assert.equal(warning.hidden, true);
    view.id('settings').focus();
    reply = warned;
    await view.clock.advance(250);
    assert.equal(warning.hidden, false);
    assert.equal(view.document.activeElement, view.id('settings'));
    assert.equal(view.id('play-result').hidden, true);
    reply = { phase: 'idle', warning: warned.warning };
    await view.clock.advance(250);
    assert.equal(warning.hidden, false);
    accepted = false;
    play.click();
    await view.clock.advance(0);
    assert.equal(warning.hidden, true);
    accepted = true;
    reply = warned;
    play.click();
    await view.clock.advance(0);
    assert.equal(warning.hidden, false);
    view.id('stop-play').click();
    await view.clock.advance(250);
    assert.equal(warning.hidden, true);
    reply = { phase: 'idle' };
    await view.clock.advance(250);
    assert.equal(warning.hidden, true);
});

test('show26 Play launches the local server and Play offline requests offline mode', async () => {
    const view = open({ ready: true, setUp: true, version: '01.018.000', runtimeVersion: '0.1.0-preview.1',
        cardContent: { catalogue: true, pictures: 8 } }, {
        'play-show26': true,
        'verify-show26': { busy: true },
        'get-show26-verify': { busy: false, message: 'Verified.' },
        'fetch-show26-cards': { busy: false, message: 'Cards updated.' }
    });
    await view.clock.advance(0);
    assert.equal(view.id('play').textContent, 'Play');
    assert.equal(view.id('show26-play-offline').textContent, 'Play offline');
    assert.equal(view.id('show26-play-offline').disabled, false);
    assert.equal(view.id('show26-fetch-cards').textContent, 'Download special cards');
    assert.equal(view.id('cards-panel').hidden, false);
    assert.equal(view.id('cards-panel').contains(view.id('show26-fetch-cards')), true);
    assert.equal(view.id('cards-download').hidden, true);
    assert.equal(view.id('unlock-all-cards-row').hidden, true);
    assert.equal(view.id('versus-open').hidden, true);
    for (const id of ['play', 'show26-play-offline', 'verify', 'show26-fetch-cards']) {
        view.id(id).click();
        await view.clock.advance(0);
    }
    assert.deepEqual(view.requests.filter(({ command }) => command === 'play-show26').map(({ payload }) => payload.mode),
        ['online', 'offline']);
    assert.equal(view.requests.filter(({ command }) => command === 'verify-show26').length, 1);
    assert.equal(view.requests.filter(({ command }) => command === 'fetch-show26-cards').length, 1);
    assert.equal(view.id('show26-cards-result').textContent, 'Cards updated.');
    view.id('show26').click();
    await view.clock.advance(0);
    assert.equal(view.id('show26-cards-result').textContent, 'Cards updated.');
});

test('show26 Cards displays carried pictures at startup and refreshes them after setup', async () => {
    const game = {
        ready: true, setUp: true, sourcePath: 'Q:\\Dump', runtimePath: 'R:\\Preview',
        cardContent: { catalogue: true, pictures: 3374 }
    };
    const view = open(game, {
        'setup-show26': () => {
            game.cardContent = { catalogue: true, pictures: 0 };
            return { busy: false, succeeded: true, step: 5 };
        }
    });
    const status = () => view.id('show26-cards-status');
    await view.clock.advance(0);
    assert.equal(status().textContent, 'Card data and pictures are ready (3,374 pictures).');
    assert.equal(view.id('show26-fetch-cards').textContent, 'Download special cards');
    assert.equal(view.requests.some(({ command }) => command === 'fetch-show26-cards'), false);
    view.id('game-more').click();
    view.id('setup-again').click();
    view.id('show26-setup-start').click();
    await view.clock.advance(0);
    assert.equal(status().textContent, 'Card data or pictures are missing.');
});

test('show26 Cards does not display a readiness message for an empty run', async () => {
    const view = open({ ready: true, setUp: true, cardContent: { catalogue: false, pictures: 0 } });
    await view.clock.advance(0);
    assert.equal(view.id('show26-cards-status').hidden, true);
    assert.equal(view.id('show26-fetch-cards').disabled, false);
});

test('show26 Cards shows silent progress, then totals, then the picture count from disk', async () => {
    let card = { busy: true, elapsedSeconds: 0, picturesSaved: 0 };
    const game = { ready: true, setUp: true };
    const view = open(game, {
        'fetch-show26-cards': () => card,
        'get-show26-cards': () => card
    });
    view.window.showMessageBox = async (_title, body) => {
        assert.match(body, /30 minutes or more.*keep using.*cancel/i);
        assert.doesNotMatch(body, /continues/i);
        assert.equal(view.requests.some(row => row.command === 'fetch-show26-cards'), false);
        return 1;
    };
    const id = name => view.id('show26-cards-' + name);
    await view.clock.advance(0);
    view.id('show26-fetch-cards').click();
    await view.clock.advance(0);
    assert.equal(id('fallback').textContent, 'Pictures saved: 0 · Elapsed 0:00');
    card = { busy: true, elapsedSeconds: 543, picturesSaved: 1115 };
    await view.clock.advance(250);
    assert.equal(id('fallback').textContent, 'Pictures saved: 1,115 · Elapsed 9:03');
    assert.equal(id('progress-row').hidden, true);
    assert.equal(id('pictures-row').hidden, true);
    assert.equal(view.id('show26-fetch-cards').disabled, true);
    assert.equal(view.id('cards-download').hidden, true);

    card = { busy: true, page: 2, total: 3 };
    await view.clock.advance(250);
    assert.equal(id('fallback').hidden, true);
    assert.equal(id('progress-row').hidden, false);
    assert.match(id('progress-text').textContent, /Page 2 of 3.*Estimating time left/);
    assert.equal(id('progress').getAttribute('value'), '2');
    assert.equal(id('progress').getAttribute('max'), '3');

    card = { busy: true, page: 3, total: 3, elapsedSeconds: 544 };
    await view.clock.advance(250);
    assert.match(id('fallback').textContent, /Elapsed 9:04/);
    assert.equal(id('progress-row').hidden, true);
    assert.equal(id('pictures-row').hidden, true);

    card = { busy: true, page: 3, total: 3, pictures: 4, pictureTotal: 8 };
    await view.clock.advance(250);
    assert.equal(id('pictures-row').hidden, false);
    assert.equal(id('pictures-text').textContent, 'Card pictures: 4 of 8 · Estimating time left…');
    assert.equal(id('pictures').getAttribute('value'), '4');
    assert.equal(id('pictures').getAttribute('max'), '8');

    await view.clock.advance(1000);
    card = { busy: true, page: 3, total: 3, pictures: 5, pictureTotal: 8 };
    await view.clock.advance(250);
    assert.equal(id('pictures-text').textContent, 'Card pictures: 5 of 8 · less than a minute left');
    assert.equal(id('fallback').hidden, true);

    card = { busy: false, result: 'complete' };
    game.cardContent = { catalogue: true, pictures: 8 };
    await view.clock.advance(250);
    assert.equal(id('status').textContent, 'Card data and pictures are ready (8 pictures).');
    assert.equal(id('progress-row').hidden, true);
    assert.equal(id('pictures-row').hidden, true);
    assert.equal(view.id('show26-fetch-cards').disabled, false);
});

test('show26 Cards clears progress after failure or cancellation and keeps the diagnostic log', async () => {
    let card = {};
    const view = open({ ready: true, setUp: true }, {
        'fetch-show26-cards': { busy: true, elapsedSeconds: 0, picturesSaved: 0 },
        'cancel-show26-cards': true,
        'get-show26-cards': () => card
    });
    view.window.showMessageBox = async () => 1;
    await view.clock.advance(0);
    for (const [reply, expected] of [
        [{ result: 'failed', message: 'Prepare failed: fixture', log: 'Q:/fixture/card.log' },
            /card download failed.*Prepare failed: fixture.*card\.log/],
        [{ result: 'canceled' }, /card download was canceled/]
    ]) {
        view.id('show26-fetch-cards').click();
        await view.clock.advance(0);
        if (reply.result === 'canceled') {
            assert.equal(view.id('show26-cancel-cards').hidden, false);
            view.id('show26-cancel-cards').click();
            await view.clock.advance(0);
            assert.equal(view.requests.filter(row => row.command === 'cancel-show26-cards').length, 1);
            assert.equal(view.id('show26-cancel-cards').disabled, true);
        }
        card = { busy: false, ...reply };
        await view.clock.advance(250);
        assert.equal(view.id('show26-cards-fallback').hidden, true);
        assert.equal(view.id('show26-cards-pictures-row').hidden, true);
        assert.match(view.id('show26-cards-result').textContent, expected);
        assert.equal(view.id('show26-fetch-cards').disabled, false);
        assert.equal(view.id('cards-download').hidden, true);
    }
});

test('show26 exposes Manage updates and translates setup and package update strings', async () => {
    for (const language of ['en', 'fr', 'es', 'ru']) {
        const view = open({ ready: true }, { 'get-settings': { language } });
        await view.clock.advance(0);
        assert.equal(view.id('manage-updates').hidden, false, language);
        const i18n = view.window.LauncherI18n;
        for (const key of ['setupIntro', 'dumpHelp', 'checkGame', 'download', 'verifyPackage', 'prepare',
            'manual', 'choosePackage', 'progress', 'updateIntro', 'updateNote', 'carryUpdateNote', 'keptSpace', 'downloaded',
            'cardsReadyCount', 'cardsPartial', 'metadataAccepted']) {
            const value = i18n.t('show26.' + key);
            assert.notEqual(value, 'show26.' + key, language);
            if (language !== 'en') {
                i18n.setLanguage('en');
                assert.notEqual(value, i18n.t('show26.' + key), language + ' ' + key);
                i18n.setLanguage(language);
            }
        }
    }
});

test('show26 setup reuses the current run unless the player asks for a fresh one', async () => {
    const view = open({ ready: true, setUp: true, sourcePath: 'Q:\\Dump', runtimePath: 'R:\\Preview' }, {
        'setup-show26': { busy: false, succeeded: true, step: 5 }
    });
    await view.clock.advance(0);
    view.id('game-more').click();
    view.id('setup-again').click();
    const fresh = view.id('show26-fresh-run');
    assert.equal(fresh.checked, false);
    view.id('show26-setup-start').click();
    await view.clock.advance(0);
    assert.equal(view.id('setup-done').hidden, false);
    assert.equal(view.id('setup-metadata').hidden, true);
    view.id('setup-done').click();
    view.id('game-more').click();
    view.id('setup-again').click();
    fresh.checked = true;
    fresh.dispatchEvent({ type: "change" });
    view.id('show26-setup-start').click();
    await view.clock.advance(0);
    assert.deepEqual(view.requests.filter(({ command }) => command === 'setup-show26').map(({ payload }) => payload.freshRun),
        [false, true]);
});

test('show26 shows byte progress and Cancel returns to the chosen app0 folder', async () => {
    let canceled = false;
    const view = open({ sourcePath: 'Q:\\app0' }, {
        'setup-show26': { busy: true, step: 1, done: 631105, total: 2890000, canCancel: true },
        'cancel-show26-setup': () => { canceled = true; return true; },
        'get-show26-setup': () => ({ busy: false, canceled })
    });
    await view.clock.advance(0);
    view.id('setup-open').click();
    view.id('show26-setup-start').click();
    await view.clock.advance(0);
    assert.equal(view.id('setup-progress').hidden, false);
    assert.equal(view.id('setup-pending').getAttribute('aria-valuenow'), '21');
    assert.equal(view.id('unpack-progress').textContent, '0.6 of 2.9 MB (21%)');
    assert.deepEqual(view.id('setup-stages').querySelectorAll('.stage-name').filter(node => !node.parentElement.hidden)
        .map(node => node.textContent),
        ['Check game folder', 'Download package', 'Verify package', 'Prepare game', 'Finish']);
    view.id('cancel-unpack').click();
    await view.clock.advance(200);
    assert.equal(view.id('show26-setup-picker').hidden, false);
    assert.equal(view.id('show26-dump-path').value, 'Q:\\app0');
});

test('show26 formats both progress numbers in one unit in all four languages', async () => {
    for (const [language, expected] of Object.entries({
        en: /^0\.6 of 2\.9\sMB \(21%\)$/,
        fr: /^0,6 sur 2,9\sMo \(21\s%\)$/,
        es: /^0,6 de 2,9\sMB \(21\s%\)$/,
        ru: /^0,6 из 2,9\sМБ \(21\s%\)$/
    })) {
        const view = open({ sourcePath: 'Q:\\app0' }, {
            'get-settings': { language },
            'setup-show26': { busy: true, step: 1, done: 631105, total: 2890000 }
        });
        await view.clock.advance(0);
        view.id('setup-open').click();
        view.id('show26-setup-start').click();
        await view.clock.advance(0);
        assert.match(view.id('unpack-progress').textContent, expected, language);
    }
});

test('show26 Settings offers the downloaded package and explains what happens to the old run', async () => {
    let channel = '';
    let phase = 'idle';
    const view = open({ ready: true, setUp: true, sourcePath: 'Q:\\app0', runtimePath: 'R:\\Preview' }, {
        'set-game-channel': payload => { channel = payload.channel; return true; },
        'check-game-channel': () => { phase = 'available'; return true; },
        'download-game-channel': () => { phase = 'ready'; return true; },
        'get-game-channel': () => ({ game: 'show26', setting: channel, channel: channel || 'stable',
            installed: '0.1.4', phase, latest: '0.1.5', missing: 2 * 1024 * 1024, hasRun: true, keptBytes: 6 * 1024 * 1024 }),
        'setup-show26': { busy: false, step: 5, succeeded: true }
    });
    await view.clock.advance(0);
    assert.equal(view.id('game-channel-version-show26').textContent, 'Package version 0.1.4');
    const select = view.id('game-channel-show26');
    assert.deepEqual(select.querySelectorAll('option').map(item => item.textContent),
        ['Same as the launcher (Stable)', 'Stable', 'Beta']);
    select.value = 'beta';
    select.dispatchEvent(new view.window.Event('change'));
    await view.clock.advance(0);
    assert.equal(view.id('game-channel-show26').value, 'beta');
    view.id('check-parts').click();
    await view.clock.advance(0);
    assert.equal(view.requests.some(({ command, payload }) => command === 'check-game-channel' && payload.game === 'show26'), true);
    assert.match(view.id('game-channel-status-show26').textContent, /2\.0 MB/);
    view.id('game-channel-download-show26').click();
    await view.clock.advance(0);
    assert.equal(view.id('game-channel-status-show26').textContent, '0.1.5 is downloaded.');
    assert.match(view.id('show26-update-note').textContent, /previous run and its saves stay/);
    assert.match(view.id('show26-kept-space').textContent, /6\.0 MB/);
    view.id('settings-setup-show26').click();
    await view.clock.advance(0);
    assert.match(view.id('setup-lede').textContent, /0\.1\.5/);
    assert.equal(view.id('show26-fresh-run-row').hidden, true);
    view.id('show26-setup-start').click();
    await view.clock.advance(0);
    assert.equal(view.requests.find(({ command }) => command === 'setup-show26').payload.packageVersion, '0.1.5');
});

test('Show 26 keeps the app0 choice when opening Setup Updates and choosing a cached package', async () => {
    const source = 'Q:/Fixture/Chosen app0';
    const version = '0.1.5';
    const view = open({}, {
        'browse-folder': source,
        'get-game-channel': { game: 'show26', phase: 'ready', latest: version },
        'setup-show26': { busy: false, succeeded: true }
    });
    await view.clock.advance(0);
    view.id('setup-open').click();
    view.id('show26-dump-pick').click();
    await view.clock.advance(0);
    assert.equal(view.id('show26-dump-path').value, source);
    view.id('setup-back').click();
    await view.clock.advance(0);
    view.id('manage-updates').click();
    await view.clock.advance(0);
    assert.equal(view.id('show26-dump-path').value, source);
    const setup = view.id('settings-setup-show26');
    assert.equal(view.id('setup-game-updates').contains(setup), true);
    setup.click();
    await view.clock.advance(0);
    assert.equal(view.id('show26-dump-path').value, source);
    assert.match(view.id('setup-lede').textContent, /0\.1\.5/);
    view.id('show26-setup-start').click();
    await view.clock.advance(0);
    const request = view.requests.find(({ command }) => command === 'setup-show26');
    assert.equal(request.payload.packageVersion, version);
});

test('show26 Settings names both versions when saves carry over and explains reopening a previous run', async () => {
    let reopen = false;
    const view = open({ runtimeVersion: '0.1.4', ready: true }, {
        'get-game-channel': () => ({ game: 'show26', phase: 'ready', latest: '0.1.5',
            installed: '0.1.4', hasRun: true, carryOver: !reopen, reopen })
    });
    await view.clock.advance(0);
    assert.equal(view.id('show26-update-note').textContent,
        'Set up again to switch to 0.1.5. Your saves and progress are copied over; 0.1.4 stays as it was.');
    reopen = true;
    await view.window.GameChannelView.reread();
    assert.match(view.id('show26-update-note').textContent, /reopen this version’s previous run/);
});

test('show26 asks before starting a package that cannot copy the selected version’s progress', async () => {
    const view = open({ ready: true, setUp: true, sourcePath: 'Q:\\app0', runtimePath: 'R:\\Preview' }, {
        'get-game-channel': { game: 'show26', phase: 'ready', latest: '0.1.5', hasRun: true },
        'setup-show26': ({ confirmFresh }) => confirmFresh ?
            { succeeded: true, step: 5 } : { confirmFresh: 'verified-package', previousVersion: '0.1.4' }
    });
    const decisions = [0, 1];
    const prompts = [];
    view.window.showMessageBox = async (title, message) => {
        prompts.push({ title, message });
        return decisions.shift();
    };
    await view.clock.advance(0);
    view.id('settings-setup-show26').click();
    await view.clock.advance(0);
    view.id('show26-setup-start').click();
    await view.clock.advance(0);
    assert.equal(view.id('show26-setup-picker').hidden, false);
    assert.match(prompts[0].message, /saves and progress stay in version 0\.1\.4/);
    assert.equal(view.requests.filter(entry => entry.command === 'setup-show26').length, 1);
    view.id('show26-setup-start').click();
    await view.clock.advance(0);
    assert.equal(view.requests.filter(entry => entry.command === 'setup-show26').at(-1).payload.confirmFresh, 'verified-package');
    assert.equal(view.id('setup-done').hidden, false);
});

test('show26 marks the save copy stage as failed when the target package refuses it', async () => {
    const view = open({ sourcePath: 'Q:\\app0' }, {
        'setup-show26': { busy: true, carrying: true, step: 4 },
        'get-show26-setup': { busy: false, carrying: true, step: 4, message: 'Prepare failed: saved progress is incompatible' }
    });
    await view.clock.advance(0);
    view.id('setup-open').click();
    view.id('show26-setup-start').click();
    await view.clock.advance(0);
    const stage = view.id('setup-stages').querySelector('[data-stage="carry"]');
    assert.equal(stage.hidden, false);
    assert.equal(stage.querySelector('.stage-name').textContent, 'Copy your saves and progress');
    assert.equal(stage.classList.contains('current'), true);
    await view.clock.advance(200);
    assert.equal(stage.classList.contains('failed'), true);
    assert.equal(view.id('setup-retry').hidden, false);
});

test('show26 cleanup appears under Updates, asks for consent and opens the archive', async () => {
    const item = { game: 'show26', phase: 'up-to-date', multipart: true, installed: '0.1.8', restore: '0.1.7',
        canClean: true, keptBytes: 2 * 1024 ** 3, archivedSaves: true,
        cleanupNotice: String(Math.round(6.1 * 1024 ** 3)) };
    const view = open({ ready: true }, {
        'get-game-channel': () => ({ ...item }),
        'ack-show26-cleanup': () => { item.cleanupNotice = ''; return true; },
        'cleanup-show26': () => { item.keptBytes = 1536 * 1024 ** 2; return true; },
        'open-show26-archive': true
    });
    const selections = [0, 1];
    const prompts = [];
    view.window.showMessageBox = async (title, body) => {
        prompts.push({ title, body });
        return selections.shift();
    };
    const calls = command => view.requests.filter(entry => entry.command === command);
    await view.clock.advance(0);
    assert.equal(calls('ack-show26-cleanup').length, 0);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    const action = view.id('settings-cleanup-show26');
    const archive = view.id('settings-open-show26-archive');
    assert.equal(action.parentElement, view.id('show26-cleanup-row'));
    assert.equal(view.id('game-settings-updates').contains(action), true);
    assert.equal(action.className, 'update-link');
    assert.equal(action.hidden, false);
    assert.equal(archive.hidden, false);
    assert.match(archive.textContent, /Saves from an older run archived/);
    assert.equal(view.id('show26-cleanup-note').textContent, 'Removed 6.1 GB of old Show 26 files');
    assert.equal(calls('ack-show26-cleanup').length, 1);
    archive.click();
    action.click();
    await view.clock.advance(0);
    assert.equal(calls('open-show26-archive').length, 1);
    assert.equal(calls('cleanup-show26').length, 0);
    assert.match(prompts[0].body, /packages, runs, prepared files and unused downloads/);
    assert.match(prompts[0].body, /will be archived/);
    action.click();
    await view.clock.advance(0);
    assert.equal(calls('cleanup-show26').length, 1);
    assert.match(view.id('show26-kept-space').textContent, /1536 MB/);
    assert.equal(calls('ack-show26-cleanup').length, 1);
    item.canClean = false;
    item.phase = 'pending';
    await view.window.GameChannelView.reread();
    assert.equal(action.hidden, true);
    for (const language of ['en', 'fr', 'es', 'ru']) {
        view.window.LauncherI18n.setLanguage(language);
        for (const key of ['cleanup', 'cleaning', 'cleanupConfirm', 'cleanupRemoved', 'gb', 'openArchive', 'cleanupRetry']) {
            assert.notEqual(view.window.LauncherI18n.t('show26.' + key, { size: '6.1 GB' }), 'show26.' + key);
        }
    }
});

test('show26 offers the exact release files during download and after setup stops, and retries with selected ZIPs', async () => {
    const files = [{ name: 'show26-pc-0.1.8.zip', size: 528038544 }];
    let tries = 0;
    const view = open({}, {
        'browse-folder': 'Q:\\Dump app0',
        'browse-zip-files': ['R:\\renamed.zip'],
        'setup-show26': () => ++tries === 1 ?
            { busy: true, step: 1, total: 528038544, downloadAssets: files, downloadVersion: '0.1.8', releasePage: true } :
            { busy: false, step: 1, importError: 'mismatch', downloadAssets: files, downloadVersion: '0.1.8', releasePage: true },
        'get-show26-setup': { busy: false, step: 1, message: 'Connection closed',
            downloadAssets: files, downloadVersion: '0.1.8', releasePage: true }
    });
    await view.clock.advance(0);
    view.id('setup-open').click();
    view.id('show26-dump-pick').click();
    await view.clock.advance(0);
    view.id('show26-setup-start').click();
    await view.clock.advance(0);
    assert.match(view.id('setup-zip-import').textContent, /show26-pc-0\.1\.8\.zip \(528 MB\).*Release page/s);
    await view.clock.advance(200);
    assert.equal(view.id('setup-title').textContent, 'Set up stopped');
    view.id('setup-zip-import').querySelector('button').click();
    await view.clock.advance(0);
    const request = view.requests.filter(item => item.command === 'setup-show26').at(-1).payload;
    assert.equal(request.downloadVersion, '0.1.8');
    assert.deepEqual(Array.from(request.downloadFiles), ['R:\\renamed.zip']);
    assert.match(view.id('setup-zip-import').textContent, /This isn’t show26-pc-0\.1\.8\.zip/);
});

test('show26 switches its active ZIP download to selected local files after cancellation completes', async () => {
    const downloadAssets = [{ name: 'show26-runtime.zip', size: 100 }, { name: 'show26-server.zip', size: 200 }];
    const download = { busy: true, step: 1, total: 300, downloadAssets, downloadVersion: '0.1.9', releasePage: true };
    let canceled = false;
    const view = open({}, {
        'browse-folder': 'Q:\\Dump app0',
        'browse-zip-files': ['R:\\runtime.zip', 'R:\\server.zip'],
        'setup-show26': payload => payload.downloadFiles ? { succeeded: true, busy: false, step: 5 } : download,
        'get-show26-setup': () => canceled ? { busy: false, step: 1, canceled: true } : download,
        'cancel-show26-setup': () => { canceled = true; return true; }
    });
    await view.clock.advance(0);
    view.id('setup-open').click();
    view.id('show26-dump-pick').click();
    await view.clock.advance(0);
    view.id('show26-setup-start').click();
    await view.clock.advance(0);
    view.id('setup-zip-import').querySelector('button').click();
    await view.clock.advance(250);
    assert.equal(view.requests.find(item => item.command === 'browse-zip-files').payload.multiple, true);
    assert.equal(view.requests.find(item => item.command === 'cancel-show26-setup').payload.downloadOnly, true);
    const setups = view.requests.filter(item => item.command === 'setup-show26');
    assert.equal(setups.length, 2);
    assert.deepEqual(Array.from(setups[1].payload.downloadFiles), ['R:\\runtime.zip', 'R:\\server.zip']);
    assert.equal(view.id('setup-zip-import').hidden, true);
    assert.equal(view.id('setup-done').hidden, false);
});

test('Game Settings uses short graphics labels in all four languages', async () => {
    const view = open({ ready: true });
    await view.clock.advance(0);
    const resolution = view.document.querySelector('label[for="resolution"]');
    const fullscreen = view.document.querySelector('label[for="fullscreen"]');
    const render = view.document.querySelector('label[for="show26-render-size"]');
    for (const [language, size, switchLabel, renderLabel] of [
        ['en', 'Window size', 'Fullscreen', 'Render size'],
        ['fr', 'Taille de la fenêtre', 'Plein écran', 'Résolution de rendu'],
        ['es', 'Tamaño de la ventana', 'Pantalla completa', 'Resolución de renderizado'],
        ['ru', 'Размер окна', 'Полноэкранный режим', 'Разрешение рендеринга']
    ]) {
        view.window.LauncherI18n.setLanguage(language);
        view.window.LauncherI18n.applyStaticTranslations();
        assert.equal(resolution.textContent, size);
        assert.equal(fullscreen.textContent.trim(), switchLabel);
        assert.equal(render.textContent, renderLabel);
    }
    assert.equal(view.id('show26-render-scope'), null);
    assert.match(view.id('show26-render-size').getAttribute('aria-describedby'), /show26-render-help/);
});

const shadowStrings = {
    en: { label: 'Lighter shadows (saves video memory)', auto: 'Auto', on: 'On', off: 'Off',
        help: 'Uses smaller shadow maps, about 200 MB less video memory, slightly softer shadows near objects.',
        autoOn: 'Auto: On (GTX 1660 Ti, 6 GB)', autoOff: 'Auto: Off (RTX 4070, 12 GB)',
        undetected: 'Auto: Off (graphics card not detected)',
        autoSet: 'Set to 1080p for your 6 GB graphics card; change it here. For smoother play, try 720p.' },
    fr: { label: 'Ombres allégées (économise la mémoire vidéo)', auto: 'Auto', on: 'Activé', off: 'Désactivé',
        help: 'Cartes d’ombres plus petites : environ 200 Mo de mémoire vidéo en moins, ombres un peu plus douces près des objets.',
        autoOn: 'Auto : activé (GTX 1660 Ti, 6 Go)', autoOff: 'Auto : désactivé (RTX 4070, 12 Go)',
        undetected: 'Auto : désactivé (carte graphique non détectée)',
        autoSet: 'Réglée sur 1080p pour votre carte graphique de 6 Go ; modifiable ici. Pour un jeu plus fluide, essayez 720p.' },
    es: { label: 'Sombras ligeras (ahorra memoria de vídeo)', auto: 'Auto', on: 'Sí', off: 'No',
        help: 'Usa mapas de sombras más pequeños: unos 200 MB menos de memoria de vídeo y sombras algo más suaves cerca de los objetos.',
        autoOn: 'Auto: sí (GTX 1660 Ti, 6 GB)', autoOff: 'Auto: no (RTX 4070, 12 GB)',
        undetected: 'Auto: no (no se detectó la tarjeta gráfica)',
        autoSet: 'Ajustada a 1080p para tu tarjeta gráfica de 6 GB; puedes cambiarla aquí. Para un juego más fluido, prueba 720p.' },
    ru: { label: 'Облегчённые тени (экономят видеопамять)', auto: 'Авто', on: 'Вкл.', off: 'Выкл.',
        help: 'Карты теней меньшего размера: примерно на 200 МБ меньше видеопамяти, тени у объектов чуть мягче.',
        autoOn: 'Авто: вкл. (GTX 1660 Ti, 6 ГБ)', autoOff: 'Авто: выкл. (RTX 4070, 12 ГБ)',
        undetected: 'Авто: выкл. (видеокарта не обнаружена)',
        autoSet: 'Выбрано 1080p для вашей видеокарты на 6 ГБ; можно изменить здесь. Для более плавной игры попробуйте 720p.' }
};
const smallCard = { checking: false, detected: true, on: true, name: 'NVIDIA GeForce GTX 1660 Ti', mib: 6144 };
const largeCard = { checking: false, detected: true, on: false, name: 'NVIDIA GeForce RTX 4070', mib: 12282 };

function shadowState(view) {
    return Array.from(view.id('show26-shadows').querySelectorAll('[data-choice]'),
        button => [button.dataset.choice, button.getAttribute('aria-checked'), button.classList.contains('on')]);
}

test('Show 26 hides Lighter shadows for a package without the shadow_scale capability', async () => {
    const view = open({ ready: true }, {
        'get-show26-render-size': { value: 'full', sizes: ['full', '1080p', '900p', '720p'],
            shadows: { offered: false, value: 'auto', auto: smallCard } }
    });
    await view.clock.advance(0);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    assert.equal(view.id('show26-render-row').hidden, false);
    assert.equal(view.id('show26-shadows-row').hidden, true);
    assert.equal(view.requests.some(({ command }) => command === 'set-show26-shadows'), false);
});

test('Show 26 Lighter shadows switches Auto, On and Off and explains what Auto chose', async () => {
    let result = { value: 'full', sizes: ['full', '1080p'], shadows: { offered: true, value: 'auto', auto: { checking: true } } };
    const saved = [];
    const view = open({ ready: true }, {
        'get-show26-render-size': () => result,
        'set-show26-shadows': ({ value }) => {
            saved.push(value);
            result = { ...result, shadows: { ...result.shadows, value } };
            return { ...result, accepted: true };
        }
    });
    await view.clock.advance(0);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    const auto = view.id('show26-shadows-auto');
    assert.equal(view.id('show26-shadows-row').hidden, false);
    assert.deepEqual(shadowState(view), [['auto', 'true', true], ['on', 'false', false], ['off', 'false', false]]);
    assert.equal(auto.textContent, 'Auto: checking the graphics card…');
    result = { ...result, shadows: { ...result.shadows, auto: smallCard } };
    await view.clock.advance(500);
    assert.equal(auto.textContent, 'Auto: On (GTX 1660 Ti, 6 GB)');
    assert.equal(auto.hidden, false);
    result = { ...result, shadows: { ...result.shadows, auto: largeCard } };
    await view.clock.advance(500);
    assert.equal(auto.textContent, 'Auto: Off (RTX 4070, 12 GB)');
    result = { ...result, shadows: { ...result.shadows, auto: { checking: false, detected: false, on: false, mib: 0 } } };
    await view.clock.advance(500);
    assert.equal(auto.textContent, 'Auto: Off (graphics card not detected)');

    view.id('show26-shadows-choice-on').click();
    await view.clock.advance(0);
    assert.deepEqual(saved, ['on']);
    assert.deepEqual(shadowState(view), [['auto', 'false', false], ['on', 'true', true], ['off', 'false', false]]);
    assert.equal(auto.hidden, true);
    view.id('show26-shadows-choice-off').click();
    await view.clock.advance(0);
    assert.deepEqual(shadowState(view), [['auto', 'false', false], ['on', 'false', false], ['off', 'true', true]]);
    view.id('show26-shadows-choice-off').click();
    await view.clock.advance(0);
    assert.deepEqual(saved, ['on', 'off']);
    view.id('show26-shadows-choice-auto').click();
    await view.clock.advance(0);
    assert.deepEqual(saved, ['on', 'off', 'auto']);
    assert.equal(auto.textContent, 'Auto: Off (graphics card not detected)');
    assert.equal(auto.hidden, false);
    assert.equal(view.id('show26-shadows-result').hidden, true);
    assert.match(view.id('show26-shadows').getAttribute('aria-describedby'), /show26-shadows-auto/);
});

test('Show 26 Lighter shadows reports a setting it could not save', async () => {
    const result = { value: 'full', sizes: ['full'], shadows: { offered: true, value: 'auto', auto: smallCard } };
    const view = open({ ready: true }, {
        'get-show26-render-size': result,
        'set-show26-shadows': { ...result, accepted: false }
    });
    await view.clock.advance(0);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    view.id('show26-shadows-choice-off').click();
    await view.clock.advance(0);
    assert.deepEqual(shadowState(view)[0], ['auto', 'true', true]);
    assert.equal(view.id('show26-shadows-result').textContent, 'Could not save this setting.');
});

test('Show 26 Lighter shadows and the automatic render size line read in all four languages', async () => {
    for (const [language, text] of Object.entries(shadowStrings)) {
        let result = { value: '1080p', sizes: ['full', '1080p', '900p', '720p'], autoSize: { size: '1080p', mib: 6144 },
            shadows: { offered: true, value: 'auto', auto: smallCard } };
        const view = open({ ready: true }, { 'get-settings': { language }, 'get-show26-render-size': () => result });
        await view.clock.advance(0);
        view.id('game-settings-open').click();
        await view.clock.advance(0);
        assert.equal(view.id('show26-shadows-label').textContent, text.label);
        assert.equal(view.id('show26-shadows-help').textContent, text.help);
        assert.deepEqual(Array.from(view.id('show26-shadows').querySelectorAll('[data-choice]'), button => button.textContent),
            [text.auto, text.on, text.off]);
        assert.equal(view.id('show26-shadows-auto').textContent, text.autoOn);
        assert.equal(view.id('show26-render-auto').textContent, text.autoSet);
        result = { ...result, shadows: { ...result.shadows, auto: largeCard } };
        await view.clock.advance(500);
        assert.equal(view.id('show26-shadows-auto').textContent, text.autoOff);
        result = { ...result, shadows: { ...result.shadows, auto: { checking: false, detected: false } } };
        await view.clock.advance(500);
        assert.equal(view.id('show26-shadows-auto').textContent, text.undetected);
        for (const key of ['label', 'help', 'auto', 'on', 'off', 'autoOn', 'autoOff', 'autoUndetected', 'autoChecking', 'failed'])
            assert.notEqual(view.window.LauncherI18n.t('show26Shadows.' + key), 'show26Shadows.' + key);
    }
});

test('Show 26 shows the automatic render size line once and never after the player picks a size', async () => {
    let result = { value: '1080p', sizes: ['full', '1080p', '900p', '720p'], autoSize: { size: '1080p', mib: 6144 } };
    const view = open({ ready: true }, {
        'get-show26-render-size': () => result,
        'ack-show26-render-auto': () => { result = { ...result, autoSize: undefined }; return true; },
        'set-show26-render-size': ({ value }) => (result = { ...result, value, autoSize: undefined })
    });
    await view.clock.advance(0);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    const line = view.id('show26-render-auto');
    assert.equal(line.textContent, 'Set to 1080p for your 6 GB graphics card; change it here. For smoother play, try 720p.');
    assert.equal(line.hidden, false);
    await view.clock.advance(500);
    // Acknowledged once; the line stays for the rest of this visit.
    assert.equal(view.requests.filter(({ command }) => command === 'ack-show26-render-auto').length, 1);
    assert.equal(line.hidden, false);
    view.document.querySelector('[data-page="game"]').click();
    await view.clock.advance(500);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    assert.equal(line.hidden, true);
    assert.equal(view.requests.filter(({ command }) => command === 'ack-show26-render-auto').length, 1);

    // A player who picks a size while the line shows loses it at once.
    result = { ...result, autoSize: { size: '1080p', mib: 6144 } };
    await view.clock.advance(500);
    assert.equal(line.hidden, false);
    const select = view.id('show26-render-size');
    select.value = '900p';
    select.dispatchEvent(new view.window.Event('change'));
    await view.clock.advance(0);
    assert.equal(line.hidden, true);
    assert.equal(select.value, '900p');
});

test('Show 26 names Full by its menu label in the automatic render size line in all four languages', async () => {
    const expected = {
        en: 'Set to Full (game default, up to 4K) for your 12 GB graphics card; change it here.',
        fr: 'Réglée sur Maximale (par défaut, jusqu’en 4K) pour votre carte graphique de 12 Go ; modifiable ici.',
        es: 'Ajustada a Completa (predeterminada, hasta 4K) para tu tarjeta gráfica de 12 GB; puedes cambiarla aquí.',
        ru: 'Выбрано Полное (по умолчанию, до 4K) для вашей видеокарты на 12 ГБ; можно изменить здесь.'
    };
    for (const [language, text] of Object.entries(expected)) {
        const view = open({ ready: true }, { 'get-settings': { language }, 'get-show26-render-size':
            { value: 'full', sizes: ['full', '1080p', '900p', '720p'], autoSize: { size: 'full', mib: 12282 } } });
        await view.clock.advance(0);
        view.id('game-settings-open').click();
        await view.clock.advance(0);
        assert.equal(view.id('show26-render-auto').textContent, text);
    }
});

test('Show 26 suggests 720p only for cards up to 7 GB on a package that offers it', async () => {
    for (const [autoSize, sizes, expected] of [
        [{ size: '1080p', mib: 8192 }, ['full', '1080p', '900p', '720p'], 'Set to 1080p for your 8 GB graphics card; change it here.'],
        [{ size: 'full', mib: 12282 }, ['full', '1080p', '900p', '720p'],
            'Set to Full (game default, up to 4K) for your 12 GB graphics card; change it here.'],
        [{ size: '1080p', mib: 7168 }, ['full', '1080p'], 'Set to 1080p for your 7 GB graphics card; change it here.'],
        [{ size: '1080p', mib: 7168 }, ['full', '1080p', '900p', '720p'],
            'Set to 1080p for your 7 GB graphics card; change it here. For smoother play, try 720p.']]) {
        const view = open({ ready: true }, { 'get-show26-render-size': { value: autoSize.size, sizes, autoSize } });
        await view.clock.advance(0);
        view.id('game-settings-open').click();
        await view.clock.advance(0);
        assert.equal(view.id('show26-render-auto').textContent, expected);
    }
});

test('Show 26 graphics appear when setup finishes while Settings is open', async () => {
    let ready = false;
    const view = open({ sourcePath: 'Q:\\app0' }, {
        'get-show26': () => ({ sourcePath: 'Q:\\app0', ready, setUp: ready }),
        'setup-show26': { busy: true, step: 3 },
        'get-show26-setup': () => ({ busy: !ready, succeeded: ready, step: ready ? 5 : 3 })
    });
    await view.clock.advance(0);
    view.id('setup-open').click();
    view.id('show26-setup-start').click();
    await view.clock.advance(0);
    view.id('setup-back').click();
    await view.clock.advance(0);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    assert.equal(view.id('game-settings-graphics').hidden, true);
    ready = true;
    await view.clock.advance(1000);
    assert.equal(view.id('game-settings-page').hidden, false);
    assert.equal(view.id('game-settings-graphics').hidden, false);
    assert.equal(view.id('show26-render-row').hidden, false);
});
