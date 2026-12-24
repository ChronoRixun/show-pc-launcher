const assert = require('node:assert/strict');
const { page, test } = require('./harness');

// Add mod (.zip) with the Korean community's ZIP: progress, result and errors, each with a Korean line.
function open(jobs, language = 'en') {
    const queue = [...jobs];
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/mods-view.js'],
        shell: '<div class="window"></div>',
        body: '<div class="content-area"><div class="page-section" id="show26-page"><div id="show26-mods-panel"></div></div></div>',
        backend: { handle(command) {
            if (command === 'get-mods') return { installed: true, supported: true, mods: [] };
            if (command === 'browse-file') return 'Q:\\Mods\\MLB26_KR_066_FINAL.zip';
            if (command === 'import-mod') return { success: true };
            if (command === 'get-mod-import') return { active: false, finished: true, name: '', error: '', ...(queue.length > 1 ? queue.shift() : queue[0]) };
            return null;
        } }
    });
    view.window.LauncherI18n.setLanguage(language);
    return { ...view, status: () => view.document.querySelector('.content-packs-status') };
}

async function addZip(view) {
    view.window.ModsView.render('show26');
    await view.clock.advance(0);
    view.document.querySelector('.content-packs-add-zip').click();
    await view.clock.advance(0);
    await view.clock.advance(0);
}

const hangul = /[\uac00-\ud7a3]/;

test('korean zip: shows the percentage, then the note about sharing', async () => {
    const view = open([{ active: true, finished: false, koreanPercent: 40 }, { name: 'korean-translation-066', koreanPercent: 100 }]);
    await addZip(view);
    assert.equal(view.status().textContent, 'Making the Korean translation… 40%\n한글 모드를 만드는 중입니다… 40%');
    await view.clock.advance(300);
    await view.clock.advance(0);
    const [text, korean] = view.status().textContent.split('\n');
    assert.match(text, /installed and on.*please don’t share it/);
    assert.match(korean, hangul);
    assert.equal(view.status().hidden, false);
    assert.equal(view.status().classList.contains('error-text'), false);
});

test('korean zip: every error has its sentence in four languages and a Korean line', async () => {
    const errors = { koreanGameFile: { file: 'PS5/UI/LIVE.TEX' }, koreanGameFolder: {}, koreanSpace: { size: '2.6 GB' }, koreanZip: {},
                     koreanVersion: {}, koreanInstalled: { name: 'korean-066' }, koreanNeedsPackage: {}, koreanFailed: {} };
    for (const language of ['en', 'fr', 'es', 'ru']) {
        const seen = new Set();
        for (const [errorCode, errorValues] of Object.entries(errors)) {
            const view = open([{ error: 'fallback', errorCode, errorValues, koreanPercent: 0 }], language);
            await addZip(view);
            const lines = view.status().textContent.split('\n');
            assert.equal(lines.length, 2, `${language} ${errorCode}`);
            assert.doesNotMatch(lines.join(' '), /\{\{|fallback|mods\.errors/);
            assert.match(lines[1], hangul);
            assert.doesNotMatch(lines[0], hangul);
            const [value] = Object.values(errorValues);
            if (value) assert.ok(lines[0].includes(value), `${language} ${errorCode}`);
            assert.equal(view.status().classList.contains('error-text'), true);
            seen.add(lines[0]);
        }
        assert.equal(seen.size, Object.keys(errors).length, language);
    }
});

test('korean zip: other packs keep their messages without a Korean line', async () => {
    const view = open([{ error: 'x', errorCode: 'noPack', errorValues: {} }]);
    await addZip(view);
    assert.doesNotMatch(view.status().textContent, hangul);
    const installed = open([{ name: 'My mod' }]);
    await addZip(installed);
    assert.equal(installed.status().hidden, true);
});
