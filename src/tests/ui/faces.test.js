const assert = require('node:assert/strict');
const { page, test } = require('./harness');

// Show 24: the face import panel on the Mods page and the built-in pack's row.
function open(states) {
    const requests = [];
    const queue = [...states];
    let current = queue.shift();
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/mods-view.js'],
        shell: '<div class="window"></div>',
        body: '<div class="content-area"><div class="page-section" id="show24-page"><div id="show24-mods-panel"></div></div></div>',
        backend: { handle(command, payload) {
            requests.push({ command, payload: payload && { ...payload } });
            if (command === 'get-mods') {
                const answer = current;
                if (queue.length) current = queue.shift();
                return { installed: true, supported: true, mods: [], ...answer };
            }
            if (command === 'start-face-import' || command === 'cancel-face-import' || command === 'remove-face-import')
                return { success: true };
            return null;
        } }
    });
    const card = () => view.document.querySelector('.faces-card');
    const sent = command => requests.filter(item => item.command === command);
    return { ...view, card, sent };
}

const idle = { active: false, finished: false, copied: 0, total: 0, status: '', reason: '' };
const offer = { available: true, noUpdate: false, needsUpdate: false, present: false, job: idle };
const ready = { ...offer, present: true, updated: 418, newMatched: 131, skipped: 23, bytes: 1, stale: false };

async function show(view) {
    view.window.ModsView.render('show24');
    await view.clock.advance(0);
    await view.clock.advance(0);
}

test('faces: offers the import, shows progress with Cancel, then the result', async () => {
    const view = open([
        { faces: offer },
        { faces: { ...offer, job: { ...idle, active: true, copied: 0, total: 0 } } },
        { faces: { ...offer, job: { ...idle, active: true, copied: 1200, total: 4083 } } },
        { mods: [{ name: '_builtin-faces-121', builtin: true, enabled: true, files: 4085, size: 1 }],
            faces: { ...ready, job: { ...idle, finished: true, status: 'complete' } } }
    ]);
    await show(view);
    assert.match(view.card().textContent, /Bring the player faces from your 1\.21 update/);
    assert.match(view.card().textContent, /about 1\.1 GB/);
    assert.match(view.card().textContent, /online matches need the same face import on both sides/);
    view.card().querySelector('.faces-import').click();
    await view.clock.advance(0);
    await view.clock.advance(0);
    assert.equal(view.sent('start-face-import').length, 1);
    assert.match(view.card().textContent, /Importing faces…/);
    assert.ok(view.card().querySelector('.faces-cancel'));
    await view.clock.advance(500);
    await view.clock.advance(0);
    assert.match(view.card().textContent, /1200 of 4083 files/);
    view.card().querySelector('.faces-cancel').click();
    await view.clock.advance(0);
    assert.equal(view.sent('cancel-face-import').length, 1);
    await view.clock.advance(500);
    await view.clock.advance(0);
    assert.match(view.card().textContent, /549 faces imported, 23 skipped\./);
    assert.ok(view.card().querySelector('.faces-remove'));
    assert.equal(view.card().querySelector('.faces-import').textContent, 'Run again');
});

test('faces: the built-in pack is listed first under its own name, fixed in place and not removable there', async () => {
    const view = open([{ faces: ready, mods: [
        { name: '_builtin-faces-121', builtin: true, enabled: true, files: 4085, size: 1 },
        { name: 'Uniforms', enabled: true, files: 1, size: 1 }
    ] }]);
    await show(view);
    const rows = [...view.document.querySelectorAll('.content-pack')];
    assert.equal(rows.length, 2);
    assert.match(rows[0].textContent, /Faces from your 1\.21 update/);
    assert.match(rows[0].textContent, /Built in · 549 faces/);
    assert.equal(rows[0].querySelector('.content-pack-remove'), null);
    assert.equal(rows[0].querySelector('.content-pack-up').disabled, true);
    assert.equal(rows[0].querySelector('.content-pack-down').disabled, true);
    assert.equal(rows[1].querySelector('.content-pack-up').disabled, true);
    assert.ok(rows[1].querySelector('.content-pack-remove'));
});

test('faces: explains stale, incomplete, refused and engine-update states, and hides without the 1.21 update', async () => {
    const view = open([
        { faces: { ...ready, stale: true } },
        { faces: { ...ready, broken: true, stale: undefined } },
        { faces: { ...offer, job: { ...idle, finished: true, status: 'refused', reason: 'Not enough free space.' } } },
        { faces: { ...ready, needsUpdate: true } },
        { faces: { ...offer, available: false, noUpdate: true } }
    ]);
    const expect = async pattern => {
        await show(view);
        if (pattern) assert.match(view.card().textContent, pattern);
        else assert.equal(view.card(), null);
    };
    await expect(/changed since the import\. Run it again/);
    await expect(/The face import is incomplete/);
    await expect(/didn’t finish: Not enough free space\./);
    await expect(/needs a newer Show 24 engine and server/);
    await expect(null);
});

test('faces: every language carries every face import string', async () => {
    const view = open([{ faces: offer }]);
    const i18n = view.window.LauncherI18n;
    const keys = ['title', 'offer', 'note', 'size', 'import', 'rerun', 'remove', 'cancel', 'starting', 'progress', 'ready',
        'stale', 'broken', 'needsUpdate', 'failed', 'failedPlain', 'canceled', 'done', 'removeTitle', 'removeBody', 'removed',
        'removeFailed', 'rowDetails', 'skip.facesNeedsUpdate', 'skip.facesRepair', 'skip.facesConflict',
        'reasons.incomplete', 'reasons.filesMissing', 'reasons.rostersChanged', 'reasons.filesMismatch', 'reasons.outOfDate',
        'reasons.needsUpdate', 'reasons.wait', 'reasons.closeGame', 'reasons.rosterNotOriginal', 'reasons.serverRefused'];
    for (const language of ['en', 'fr', 'es', 'ru']) {
        i18n.setLanguage(language);
        for (const key of keys) assert.notEqual(i18n.t(`mods.faces.${key}`), `mods.faces.${key}`, `${language}: ${key}`);
    }
});

test('faces: coded reasons replace the English text in every language', async () => {
    const cases = [
        ['rosterNotOriginal', { file: 'ROSTER.DAT' }, /ROSTER\.DAT is not the original 1\.00 file/],
        ['serverRefused', { reason: 'Server said no' }, /The face import stopped: Server said no/],
        ['filesMissing', { name: 'NEW_ONE' }, /The face files for NEW_ONE are missing/]
    ];
    for (const language of ['en', 'fr', 'es', 'ru']) {
        for (const [code, values, pattern] of cases) {
            const view = open([{ faces: { ...offer, job: {
                ...idle, finished: true, status: 'refused', reason: 'English backend text', errorCode: code, errorValues: values
            } } }]);
            view.window.LauncherI18n.setLanguage(language);
            await show(view);
            const text = view.card().querySelector('.error-text').textContent;
            assert.equal(text, view.window.LauncherI18n.t('mods.faces.reasons.' + code, values), `${language} ${code}`);
            if (language === 'en') assert.match(text, pattern);
        }
    }
});
