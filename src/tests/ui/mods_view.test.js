const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const { page, test } = require('./harness');

// The Mods page row: a pack that lists folder entries shows folders and files.
function open(mods, calls = []) {
    return page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/mods-view.js'],
        shell: '<div class="window"></div>',
        body: '<div class="content-area"><div class="page-section" id="show24-page"><div id="show24-mods-panel"></div></div></div>',
        backend: { handle(command, data) {
            if (command === 'get-mods') return { installed: true, supported: true, mods };
            calls.push([command, data]);
            return command === 'copy-to-clipboard' ? { success: true } : null;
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

test('mods view: the folded line lists every path the game does not have', async () => {
    const paths = Array.from({ length: 10 }, (_, index) => `PS4/UI/NEW_FILE_${index}.BIN`);
    const view = open([
        { name: 'Ten', enabled: true, files: 10, size: 1024,
            missingDestinationCount: 10, missingDestinations: paths }
    ]);
    await render(view);
    const details = view.document.querySelector('.mod-adds');
    assert.ok(details);
    const items = [...details.querySelectorAll('li')];
    assert.equal(items.length, 10);
    assert.deepEqual(items.map(item => item.textContent), paths);
    // Only a list cut at the backend's 4,096-path cap gets a "more" line.
    assert.ok(!details.textContent.includes('Other missing paths'));
    const css = fs.readFileSync(path.join(__dirname, '../../launcher-ui/assets/css/main.css'), 'utf8');
    assert.match(css, /\.mod-adds-list\s*\{[^}]*max-height:\s*240px/);
    assert.match(css, /\.mod-adds-list\s*\{[^}]*overflow:\s*auto/);
});

test('mods view: Copy list puts every added path on the clipboard one per line', async () => {
    const paths = Array.from({ length: 10 }, (_, index) => `PS4/UI/NEW_FILE_${index}.BIN`);
    const calls = [];
    const view = open([
        { name: 'Ten', enabled: true, files: 10, size: 1024,
            missingDestinationCount: 10, missingDestinations: paths }
    ], calls);
    await render(view);
    const details = view.document.querySelector('.mod-adds');
    details.open = true;
    const button = details.querySelector('.mod-adds-copy');
    assert.equal(button.textContent, 'Copy list');
    button.click();
    await view.clock.advance(0);
    const copy = calls.find(([command]) => command === 'copy-to-clipboard');
    assert.ok(copy, JSON.stringify(calls));
    assert.equal(copy[1].text, paths.join('\n'));
    assert.deepEqual(view.toasts[0], ['Paths copied.', 'success']);
});

test('mods view: a list cut at 4,096 paths says how many more there are', async () => {
    const paths = Array.from({ length: 4096 }, (_, index) => `PS4/UI/NEW_FILE_${index}.BIN`);
    const view = open([
        { name: 'Huge', enabled: true, files: 4100, size: 1024,
            missingDestinationCount: 4100, missingDestinations: paths }
    ]);
    await render(view);
    const details = view.document.querySelector('.mod-adds');
    const items = [...details.querySelectorAll('li')];
    assert.equal(items.length, 4097);
    assert.equal(items[4096].textContent, 'Other missing paths: 4');
});
