const assert = require('node:assert/strict');
const { page, test } = require('./harness');

const DIGEST = '0123456789abcdef'.repeat(4);
const READY = {
    supported: true, busy: false, ready: true, problem: '', digest: DIGEST, versus: 1, text: 'fingerprint 1\n',
    parts: [
        { key: 'fingerprint', value: '1', source: 'launcher' },
        { key: 'engine', value: '0.2.8 ' + 'a'.repeat(64), source: 'manifests\\0.2.8\\emulator.json' },
        { key: 'packs', value: '1', source: 'data\\mods\\load-order.txt' },
        { key: 'pack-1', value: 'b'.repeat(64), source: 'data\\mods\\<Uniforms>, 3 files' },
        { key: 'unlock-all-cards', value: 'false', source: 'data\\profiles\\default\\server\\unlock-all-cards.json' },
        { key: 'versus', value: '1', source: 'runtime\\0.2.8\\emulator\\bb-probe.exe --show23-capabilities' }
    ]
};

function open(replies) {
    const requests = [];
    const setup = {
        'get-settings': { playerName: 'Player', language: 'en', theme: 'default', offline: true, channel: 'stable' },
        'get-show23': { ready: true, folder: 'Q:\\Fixture\\Install' },
        'get-launcher-update': { enabled: false }
    };
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/mods-view.js', 'app/launcher-update.js',
            'app/match-data-view.js', 'app/main.js'],
        backend: { handle(command, payload) {
            requests.push({ command, payload });
            if (command === 'get-match-data') return replies.length > 1 ? replies.shift() : replies[0];
            return setup[command] ?? null;
        } }
    });
    return { ...view, requests, id: name => view.document.getElementById(name) };
}

test('match data: the button opens a read-only view that polls until the reading is done', async () => {
    const view = open([{ supported: true, busy: true }, { supported: true, busy: true }, READY]);
    await view.clock.advance(0);
    const { id } = view;
    const button = id('match-data-open');
    assert.ok(button, 'the Match data button is added next to Mods');
    assert.equal(button.parentElement, id('mods').parentElement);
    assert.equal(button.textContent, 'Match data');
    assert.equal(id('match-data-dialog').hidden, true);
    const mark = view.requests.length;
    button.click();
    await view.clock.advance(0);
    assert.equal(id('match-data-dialog').hidden, false);
    assert.equal(id('match-data-status').textContent, 'Reading the match data…');
    assert.equal(id('match-data-refresh').disabled, true);
    assert.equal(id('match-data-digest').hidden, true);
    assert.equal(id('match-data-table').hidden, true);
    await view.clock.advance(250);
    await view.clock.advance(250);
    const calls = view.requests.filter(item => item.command === 'get-match-data');
    assert.equal(calls.length, 3);
    assert.equal(JSON.stringify(calls[0].payload), '{"game":"show23","refresh":true}');
    assert.equal(JSON.stringify(calls[1].payload), '{"game":"show23"}');
    assert.equal(id('match-data-status').textContent, 'This game engine can play head-to-head.');
    assert.equal(id('match-data-digest').hidden, false);
    assert.match(id('match-data-digest').textContent, /Fingerprint 01234567 89abcdef 01234567/);
    const rows = id('match-data-parts').querySelectorAll('tr');
    assert.equal(rows.length, READY.parts.length);
    assert.equal(rows[3].textContent, 'Mod 1' + 'b'.repeat(64) + 'data\\mods\\<Uniforms>, 3 files');
    assert.equal(rows[4].querySelector('td').textContent, 'Unlock all cards');
    assert.equal(id('match-data-refresh').disabled, false);
    // Opening and reading the view only reads.
    const writes = view.requests.slice(mark).filter(item => !item.command.startsWith('get-'));
    assert.equal(writes.map(item => item.command).join(','), '');
});

test('match data: a problem is named and no fingerprint is shown', async () => {
    const view = open([{ supported: true, busy: false, ready: false, problem: 'setup', digest: '', parts: [] }]);
    await view.clock.advance(0);
    view.id('match-data-open').click();
    await view.clock.advance(0);
    assert.equal(view.id('match-data-status').textContent, 'Set up the game first.');
    assert.equal(view.id('match-data-digest').hidden, true);
    assert.equal(view.id('match-data-table').hidden, true);
});

test('match data: an engine without the capability says so; Refresh reads again; Close stops polling', async () => {
    const view = open([{ ...READY, versus: 0 }]);
    await view.clock.advance(0);
    const { id } = view;
    id('match-data-open').click();
    await view.clock.advance(0);
    assert.equal(id('match-data-status').textContent, 'This game engine cannot play head-to-head.');
    id('match-data-refresh').click();
    await view.clock.advance(0);
    const refreshes = view.requests.filter(item => item.command === 'get-match-data' && item.payload.refresh);
    assert.equal(refreshes.length, 2);
    id('match-data-close').click();
    assert.equal(id('match-data-dialog').hidden, true);
    assert.equal(id('match-data-dialog').hasAttribute('inert'), true);
    const before = view.requests.length;
    await view.clock.advance(1000);
    assert.equal(view.requests.filter(item => item.command === 'get-match-data').length,
        view.requests.slice(0, before).filter(item => item.command === 'get-match-data').length);
});

test('match data: an earlier reading is not shown while a new one runs', async () => {
    const view = open([{ ...READY, busy: true }, READY]);
    await view.clock.advance(0);
    view.id('match-data-open').click();
    await view.clock.advance(0);
    assert.equal(view.id('match-data-status').textContent, 'Reading the match data…');
    assert.equal(view.id('match-data-digest').hidden, true);
    assert.equal(view.id('match-data-parts').querySelectorAll('tr').length, 0);
    await view.clock.advance(250);
    assert.equal(view.id('match-data-digest').hidden, false);
    assert.equal(view.id('match-data-parts').querySelectorAll('tr').length, READY.parts.length);
});
