const assert = require('node:assert/strict');
const { page, test } = require('./harness');

// Add mod (.zip): the password dialog for WinZip AES archives and translated import errors.
function open(jobs, game = 'show24') {
    const requests = [];
    const queue = [...jobs];
    let current = null;
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/mods-view.js'],
        shell: '<div class="window"></div>',
        body: `<div class="content-area"><div class="page-section" id="${game}-page"><div id="${game}-mods-panel"></div></div></div>`,
        backend: { handle(command, payload) {
            requests.push({ command, payload: payload && { ...payload } });
            if (command === 'get-mods') return { installed: true, supported: true, mods: [] };
            if (command === 'browse-file') return 'Q:\\Mods\\Traducción en español 1.01.zip';
            if (command === 'import-mod') {
                current = queue.shift();
                return { success: true };
            }
            if (command === 'get-mod-import') return { active: false, finished: true, name: '', error: '', ...current };
            return null;
        } }
    });
    const id = name => view.document.getElementById(name);
    const sent = command => requests.filter(item => item.command === command);
    const status = () => view.document.querySelector('.content-packs-status');
    return { ...view, id, sent, status, game };
}

async function addZip(view) {
    view.window.ModsView.render(view.game);
    await view.clock.advance(0);
    view.document.querySelector('.content-packs-add-zip').click();
    await view.clock.advance(0);
    await view.clock.advance(0);
}

test('mods zip: asks for a password, asks again after a wrong one, then installs', async () => {
    const view = open([
        { error: 'The mod ZIP is password-protected. Enter its password.', errorCode: 'passwordRequired', errorValues: {} },
        { error: 'The password is wrong.', errorCode: 'wrongPassword', errorValues: {} },
        { name: 'Traducción en español 1.01' }
    ]);
    await addZip(view);
    const dialog = view.id('zip-password-dialog');
    assert.equal(dialog.hidden, false);
    assert.equal(dialog.hasAttribute('inert'), false);
    assert.equal(view.id('zip-password').getAttribute('type'), 'password');
    assert.equal(view.document.activeElement, view.id('zip-password'));
    assert.match(view.id('zip-password-intro').textContent, /“Traducción en español 1\.01\.zip” is password-protected/);
    assert.equal(view.id('zip-password-error').hidden, true);
    assert.match(dialog.textContent, /After import the pack is stored unencrypted on this PC/);
    assert.match(dialog.textContent, /file names inside the ZIP stay visible/);
    assert.equal(view.sent('import-mod')[0].payload.password, undefined);

    // An empty password is not sent.
    view.id('zip-password-submit').click();
    await view.clock.advance(0);
    assert.match(view.id('zip-password-error').textContent, /Enter the password/);
    assert.equal(view.sent('import-mod').length, 1);

    view.id('zip-password').value = 'wrong-pass';
    view.id('zip-password-submit').click();
    await view.clock.advance(0);
    await view.clock.advance(0);
    assert.equal(view.sent('import-mod')[1].payload.password, 'wrong-pass');
    assert.equal(dialog.hidden, false, 'asks again');
    assert.equal(view.id('zip-password').value, '', 'the field is emptied');
    assert.match(view.id('zip-password-error').textContent, /That password is wrong/);

    view.id('zip-password').value = 'fixture-pass';
    view.id('zip-password').dispatchEvent(new view.window.KeyboardEvent('keydown', { key: 'Enter', bubbles: true }));
    await view.clock.advance(0);
    await view.clock.advance(0);
    assert.equal(view.sent('import-mod')[2].payload.password, 'fixture-pass');
    assert.equal(dialog.hidden, true);
    assert.equal(dialog.hasAttribute('inert'), true);
    assert.equal(view.id('zip-password').value, '');
    assert.deepEqual(view.toasts.at(-1), ['Installed Traducción en español 1.01.', 'success']);
    assert.equal(view.status().hidden, true);
});

test('mods zip: Cancel closes the password dialog without another import', async () => {
    const view = open([{ error: 'x', errorCode: 'passwordRequired', errorValues: {} }]);
    await addZip(view);
    view.id('zip-password').value = 'typed';
    view.id('zip-password-cancel').click();
    await view.clock.advance(0);
    assert.equal(view.id('zip-password-dialog').hidden, true);
    assert.equal(view.id('zip-password').value, '');
    assert.equal(view.sent('import-mod').length, 1);
    assert.equal(view.status().hidden, true);
    assert.equal(view.toasts.length, 0);

    // Escape in the field cancels too.
    const again = open([{ error: 'x', errorCode: 'passwordRequired', errorValues: {} }]);
    await addZip(again);
    again.id('zip-password').dispatchEvent(new again.window.KeyboardEvent('keydown', { key: 'Escape', bubbles: true }));
    await again.clock.advance(0);
    assert.equal(again.id('zip-password-dialog').hidden, true);
    assert.equal(again.sent('import-mod').length, 1);
});

test('mods zip: import errors are translated and name the entry in every language', async () => {
    const cases = [
        { errorCode: 'unsafeEntry', errorValues: { name: 'Pack/CON.txt' } },
        { errorCode: 'zipCrypto', errorValues: { name: 'Pack/a.bin' } },
        { errorCode: 'damaged', errorValues: { name: 'Pack/text.bin' } },
        { errorCode: 'duplicateEntry', errorValues: { name: 'Pack/ñ.txt' } },
        { errorCode: 'missingSource', errorValues: { source: 'es/text.bin' } }
    ];
    const expected = {
        en: [/can’t use safely: “Pack\/CON\.txt”.*Compressed \(zipped\) folder.*7-Zip.*Add mod folder/,
            /^This ZIP uses old ZipCrypto encryption, which is not safe\. Re-zip it with AES-256 in 7-Zip or WinRAR\.$/,
            /“Pack\/text\.bin” failed its integrity check/, /“Pack\/ñ\.txt” more than once/, /'es\/text\.bin' is missing/],
        fr: [/« Pack\/CON\.txt ».*Dossier compressé.*7-Zip.*Ajouter un dossier de mod/, /ZipCrypto.*AES-256 dans 7-Zip ou WinRAR/,
            /« Pack\/text\.bin » n’a pas passé le contrôle d’intégrité/, /« Pack\/ñ\.txt » plusieurs fois/, /'es\/text\.bin' est absente/],
        es: [/«Pack\/CON\.txt».*Carpeta comprimida \(en zip\).*7-Zip.*Añadir carpeta de mod/, /ZipCrypto.*AES-256 en 7-Zip o WinRAR/,
            /«Pack\/text\.bin» no superó la comprobación de integridad/, /«Pack\/ñ\.txt» más de una vez/, /'es\/text\.bin' no existe/],
        ru: [/«Pack\/CON\.txt».*Сжатая ZIP-папка.*7-Zip.*Добавить папку мода/, /ZipCrypto.*AES-256 в 7-Zip или WinRAR/,
            /«Pack\/text\.bin» не прошёл проверку целостности/, /«Pack\/ñ\.txt» встречается больше одного раза/, /'es\/text\.bin' отсутствует/]
    };
    for (const [language, patterns] of Object.entries(expected)) {
        for (let i = 0; i < cases.length; i++) {
            const view = open([{ error: 'English backend text', ...cases[i] }]);
            view.window.LauncherI18n.setLanguage(language);
            await addZip(view);
            assert.match(view.status().textContent, patterns[i], `${language} ${cases[i].errorCode}`);
            assert.ok(view.status().classList.contains('error-text'));
            assert.equal(view.id('zip-password-dialog').hidden, true);
        }
    }
    // An error without a code keeps the backend's text.
    const legacy = open([{ error: 'Something the page has no key for.' }]);
    await addZip(legacy);
    assert.equal(legacy.status().textContent, 'Something the page has no key for.');
});

test('mods zip: the password dialog and every import error exist in every language', () => {
    const view = open([]);
    const { t, setLanguage } = view.window.LauncherI18n;
    const codes = ['unsafeEntry', 'duplicateEntry', 'zipCrypto', 'unsupportedEntry', 'encrypted', 'passwordRequired',
        'wrongPassword', 'damaged', 'tooManyEntries', 'metadataLimit', 'open', 'openLarge', 'fileTooLarge', 'tooMuchData', 'staging',
        'diskSpace', 'create', 'unpack', 'cancelled', 'modsFolderUnsafe', 'folderMissing', 'folderInsideMods',
        'packFolderUnsafe', 'tooManyFiles', 'linkedFiles', 'packTooLarge', 'readFolder', 'copyFolder', 'noPack',
        'packJson', 'packJsonMissing', 'packJsonRead', 'packJsonInvalid', 'baseFolders', 'autoPath', 'autoLimit', 'notArray',
        'entryLimit', 'entryShape', 'unsafePath', 'duplicateDestination', 'missingSource', 'missingRedirect', 'nameTooLong',
        'folderSource', 'folderPath', 'folderOverlap', 'folderDestination', 'folderNeedsUpdate', 'overlayLimit', 'move', 'failed'];
    const dialog = ['title', 'intro', 'label', 'install', 'required', 'wrong', 'storedNote', 'namesNote', 'pageNote'];
    const seen = {};
    for (const language of ['en', 'fr', 'es', 'ru']) {
        setLanguage(language);
        for (const key of [...codes.map(code => 'mods.errors.' + code), ...dialog.map(name => 'mods.password.' + name), 'rosters.errors.encrypted']) {
            const text = t(key, { name: 'N', field: 'F', path: 'P', source: 'S' });
            assert.notEqual(text, key, `${language} ${key}`);
            if (language !== 'en') assert.notEqual(text, seen[key], `${language} ${key} is translated`);
            else seen[key] = text;
        }
    }
    setLanguage('en');
    assert.equal(t('mods.password.storedNote'), 'The password protects the ZIP file. After import the pack is stored unencrypted on this PC.');
    assert.equal(t('mods.password.namesNote'), 'ZIP passwords protect the files’ contents; file names inside the ZIP stay visible.');
});

test('mods zip: the Mods page explains what a ZIP password protects', async () => {
    const view = open([]);
    view.window.ModsView.render(view.game);
    await view.clock.advance(0);
    const note = view.document.querySelector('.mods-zip-note');
    assert.match(note.textContent, /Password-protected ZIPs \(AES\) are supported\. The password protects the ZIP file\. After import the pack is stored unencrypted on this PC\. ZIP passwords protect/);
});

test('mods zip: limit and folder errors carry their numbers in every language', () => {
    const view = open([]);
    const { t, setLanguage } = view.window.LauncherI18n;
    const english = {
        packJson: 'pack.json is 5.2 MiB; the limit is 4 MiB. Use folder entries to list whole folders (MLB The Show 24 Beta engine).',
        entryLimit: 'pack.json lists 5000 entries; the limit is 4,096. List whole folders as folder entries: each counts as one (MLB The Show 24 Beta engine).',
        autoLimit: 'This pack automatically maps more than 4,096 files; the limit is 4,096. List whole folders as folder entries: each counts as one (MLB The Show 24 Beta engine).',
        overlayLimit: 'Turned off for this session: enabled mods would use 4,300 of 4,096 entries. Turn off another mod or use folder entries.',
        folderNeedsUpdate: 'This mod uses folder entries. They work only with MLB The Show 24 on a Beta engine (set-v0.1.8-beta.4 or newer) for now.'
    };
    const inputs = {
        packJson: { size: '5.2', limit: '4 MiB' },
        entryLimit: { count: '5000', limit: '4,096' },
        autoLimit: { count: '4,096', limit: '4,096' },
        overlayLimit: { count: '300', total: '4,300', limit: '4,096' },
        folderNeedsUpdate: {}
    };
    setLanguage('en');
    for (const [key, text] of Object.entries(english))
        assert.equal(t('mods.errors.' + key, inputs[key]), text, key);
    const texts = {};
    for (const language of ['fr', 'es', 'ru']) {
        setLanguage(language);
        assert.match(t('mods.errors.packJson', inputs.packJson), /5\.2/, language);
        assert.match(t('mods.errors.entryLimit', inputs.entryLimit), /5000/, language);
        assert.match(t('mods.errors.overlayLimit', inputs.overlayLimit), /4,300/, language);
        for (const key of Object.keys(english)) {
            const text = t('mods.errors.' + key, inputs[key]);
            assert.notEqual(text, 'mods.errors.' + key, `${language} ${key}`);
            (texts[key] ||= new Set([english[key]])).add(text);
        }
    }
    for (const key of Object.keys(english)) assert.equal(texts[key].size, 4, key);
});

test('mods zip: a large pack shows how far it is, a small one only its name', async () => {
    const large = { en: / 1\.2 GB of 4\.8 GB \(25%\)$/, fr: / 1\.2 GB sur 4\.8 GB \(25 %\)$/, es: / 1\.2 GB de 4\.8 GB \(25 %\)$/,
        ru: / 1\.2 GB из 4\.8 GB \(25 %\)$/ };
    const shown = async (language, done, total) => {
        const job = { active: true, finished: false, done, total };
        const view = open([job]);
        view.window.LauncherI18n.setLanguage(language);
        await addZip(view);
        await view.clock.advance(0);
        const text = view.status().textContent;
        Object.assign(job, { active: false, finished: true, name: 'Big' });
        await view.clock.advance(400);
        assert.equal(view.status().textContent, '', language);
        return text;
    };
    for (const [language, text] of Object.entries(large)) {
        const said = await shown(language, 1288490189, 5153960755);
        assert.match(said, text);
        assert.match(said, /Traducción en español 1\.01\.zip/);
    }
    assert.equal(await shown('en', 900, 1000), 'Installing Traducción en español 1.01.zip…');
});

test('mods zip: too little space names what the pack needs, and the size limit is 8 GiB', async () => {
    for (const [language, text] of Object.entries({ en: /This mod needs 5\.8 GB on the drive with this game’s mods, including 1 GB/, fr: /besoin de 5\.8 GB.*1 Go/,
        es: /necesita 5\.8 GB.*1 GB/, ru: /нужно 5\.8 GB.*1 ГБ/ })) {
        const view = open([{ error: 'English backend text', errorCode: 'diskSpace', errorValues: { bytes: '6227702579' } }]);
        view.window.LauncherI18n.setLanguage(language);
        await addZip(view);
        assert.match(view.status().textContent, text, language);
        for (const code of ['fileTooLarge', 'packTooLarge']) {
            const limit = view.window.LauncherI18n.t('mods.errors.' + code);
            assert.match(limit, /8 (GiB|Gio|ГиБ)/, language + ' ' + code);
            assert.doesNotMatch(limit, /4 (GiB|Gio|ГиБ)/, language + ' ' + code);
        }
    }
});
