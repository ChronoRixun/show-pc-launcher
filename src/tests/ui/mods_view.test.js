const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const { page, test } = require('./harness');

// The Mods page row: a pack that lists folder entries shows folders and files.
function open(mods) {
    return page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/mods-view.js'],
        shell: '<div class="window"></div>',
        body: '<div class="content-area"><div class="page-section" id="show24-page"><div id="show24-mods-panel"></div></div></div>',
        backend: { handle(command) {
            if (command === 'get-mods') return { installed: true, supported: true, mods };
            return null;
        } }
    });
}

async function render(view) {
    view.window.ModsView.render('show24');
    await view.clock.advance(0);
    await view.clock.advance(0);
}

test('mods view: a pack with folder entries shows folder and file counts in every language', async () => {
    const view = open([
        { name: 'Heads', enabled: true, files: 7, folders: 2, size: 2048 },
        { name: 'One', enabled: true, files: 1, folders: 1, size: 1024 },
        { name: 'Plain', enabled: true, files: 2, folders: 0, size: 1024 }
    ]);
    const expected = {
        en: ['2 folders, 7 files, 2.0 KB', '1 folder, 1 file, 1.0 KB', '2 files, 1.0 KB'],
        fr: ['2 dossiers, 7 fichiers, 2.0 KB', '1 dossier, 1 fichier, 1.0 KB', '2 fichiers, 1.0 KB'],
        es: ['2 carpetas, 7 archivos, 2.0 KB', '1 carpeta, 1 archivo, 1.0 KB', '2 archivos, 1.0 KB'],
        ru: ['Папок: 2, файлов: 7, 2.0 KB', '1 папка, 1 файл, 1.0 KB', 'Файлов: 2, 1.0 KB']
    };
    for (const [language, metas] of Object.entries(expected)) {
        view.window.LauncherI18n.setLanguage(language);
        await render(view);
        const rows = [...view.document.querySelectorAll('.content-pack')];
        assert.equal(rows.length, 3);
        rows.forEach((row, index) => {
            const meta = row.querySelector('.mod-meta').textContent;
            assert.ok(meta.includes(metas[index]), `${language} ${index}: ${meta}`);
        });
    }
    view.window.LauncherI18n.setLanguage('en');
    assert.equal(view.window.LauncherI18n.t('mods.folderFileCount',
        { folders: 3, files: 8, size: '4.0 KB' }), '3 folders, 8 files, 4.0 KB');
});

test('mods view: the On/Off switch owns a fixed column and the pack text takes the rest', async () => {
    const view = open([
        { name: 'Long', enabled: true, files: 2, size: 1024, noOp: true,
            missingDestinationCount: 1, missingDestinations: ['PS4/UI/FRONTEND/FRONTEND.LANG_EN'] }
    ]);
    await render(view);
    const cell = view.document.querySelector('.content-pack .mod-switch');
    assert.ok(cell);
    assert.ok(cell.querySelector('input.switch.content-pack-enabled'));
    const css = fs.readFileSync(path.join(__dirname, '../../launcher-ui/assets/css/main.css'), 'utf8');
    assert.match(css, /\.mod-switch\s*\{[^}]*min-width:\s*64px/);
    assert.match(css, /\.mod-switch\s*\{[^}]*flex:\s*0 0 auto/);
    assert.match(css, /\.mod-info\s*\{[^}]*min-width:\s*0/);
});
