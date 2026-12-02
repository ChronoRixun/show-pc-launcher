const assert = require('node:assert/strict');
const { page, test } = require('./harness');

const preview = {
    key: 'show26', displayName: 'MLB The Show 26', titleId: 'PPSA30630', playableVersion: '01.018.000',
    state: 'notSetUp', features: { preview: true, versus: false },
    commands: {
        status: 'get-show26', setup: 'setup-show26', setupStatus: 'get-show26-setup',
        play: 'play-show26', playStatus: 'get-show26-play', stopPlay: 'stop-show26-play',
        verify: 'verify-show26', verifyStatus: 'get-show26-verify',
        cards: 'fetch-show26-cards', cardsStatus: 'get-show26-cards'
    }
};

function open(status = {}, replies = {}, games = [preview]) {
    const requests = [];
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/launcher-update.js', 'app/main.js'],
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

test('show26 setup picks app0 and the preview folder and surfaces the preparation refusal', async () => {
    const picks = ['Q:\\Dump app0', 'R:\\Preview'];
    const view = open({}, {
        'browse-folder': () => picks.shift(),
        'setup-show26': { busy: false, message: 'Prepare failed: eboot.bin SHA-256 does not match the supported dump' }
    });
    await view.clock.advance(0);
    view.id('setup-open').click();
    assert.equal(view.id('show26-setup-picker').hidden, false);
    assert.equal(view.id('setup-picker').hidden, true);
    view.id('show26-dump-pick').click();
    await view.clock.advance(0);
    assert.equal(view.id('show26-setup-start').disabled, true);
    view.id('show26-runtime-pick').click();
    await view.clock.advance(0);
    view.id('show26-setup-start').click();
    await view.clock.advance(0);
    const setup = view.requests.find(({ command }) => command === 'setup-show26');
    assert.equal(setup.payload.dump, 'Q:\\Dump app0');
    assert.equal(setup.payload.runtime, 'R:\\Preview');
    assert.match(view.id('show26-setup-result').textContent, /eboot\.bin SHA-256/);
    assert.equal(view.requests.some(({ command }) => command === 'fetch-show26-cards'), false);
});

test('show26 Play launches the local server and Play offline requests offline mode', async () => {
    const view = open({ ready: true, setUp: true, version: '01.018.000', runtimeVersion: '0.1.0-preview.1' }, {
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
    assert.equal(view.id('cards-download-show23').hidden, true);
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

test('show26 lists its release source as plain text in every launcher language', async () => {
    for (const [language, expected] of Object.entries({
        en: 'Updates come from show26-pc releases on GitHub.',
        fr: 'Les mises à jour sont disponibles dans les versions de show26-pc sur GitHub.',
        es: 'Las actualizaciones se publican en las versiones de show26-pc en GitHub.',
        ru: 'Обновления выходят в релизах show26-pc на GitHub.'
    })) {
        const view = open({ ready: true }, { 'get-settings': { language } });
        await view.clock.advance(0);
        const note = view.id('show26-release-note');
        assert.ok(note, language);
        assert.equal(note.hidden, false, language);
        assert.equal(note.textContent, expected, language);
        assert.equal(note.parentElement.querySelector('a'), null, language);
        assert.equal(view.id('manage-updates').hidden, true, language);
    }
});

test('show26 setup reuses the current run unless the player asks for a fresh one', async () => {
    const view = open({ ready: true, setUp: true, sourcePath: 'Q:\Dump', runtimePath: 'R:\Preview' }, {
        'setup-show26': { busy: false, message: 'Prepared.' }
    });
    await view.clock.advance(0);
    view.id('game-more').click();
    view.id('setup-again').click();
    const fresh = view.id('show26-fresh-run');
    assert.equal(fresh.checked, false);
    view.id('show26-setup-start').click();
    await view.clock.advance(0);
    fresh.checked = true;
    fresh.dispatchEvent({ type: "change" });
    view.id('show26-setup-start').click();
    await view.clock.advance(0);
    assert.deepEqual(view.requests.filter(({ command }) => command === 'setup-show26').map(({ payload }) => payload.freshRun),
        [false, true]);
});
