'use strict';

const assert = require('assert/strict');
const { page, test } = require('./harness');

test('minimize on play: All games setting defaults off, saves and reloads both ways', async () => {
    let saved;
    const writes = [];
    async function open() {
        const view = page({
            scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/main.js'],
            backend: { handle(command, payload) {
                if (command === 'get-settings') return { language: 'en', minimizeOnPlay: saved };
                if (command === 'get-games') return [];
                if (command === 'save-setting' && payload.key === 'minimizeOnPlay') {
                    writes.push(payload.value);
                    saved = payload.value === 'true';
                    return true;
                }
                return null;
            } }
        });
        await view.clock.advance(0);
        return view;
    }

    let view = await open();
    let toggle = view.document.querySelector('#settings-all-games #minimize-on-play');
    assert.ok(toggle, 'Settings > Launcher contains the minimize-on-play switch');
    assert.equal(toggle.checked, false);
    const label = view.document.querySelector('label[for="minimize-on-play"]');
    assert.ok(label, 'the switch has an associated label');
    assert.equal(label.textContent, 'Minimize the launcher while a game runs');
    const i18n = view.window.LauncherI18n;
    const translations = ['en', 'fr', 'es', 'ru'].map(language => {
        i18n.setLanguage(language);
        i18n.applyStaticTranslations();
        return label.textContent;
    });
    assert.ok(translations.every(text => text && text !== 'settings.minimizeOnPlay'));
    assert.equal(new Set(translations).size, 4);

    toggle.checked = true;
    toggle.dispatchEvent(new view.window.Event('change', { bubbles: true }));
    await view.clock.advance(0);
    view = await open();
    toggle = view.document.getElementById('minimize-on-play');
    assert.equal(toggle.checked, true);

    toggle.checked = false;
    toggle.dispatchEvent(new view.window.Event('change', { bubbles: true }));
    await view.clock.advance(0);
    view = await open();
    assert.equal(view.document.getElementById('minimize-on-play').checked, false);
    assert.deepEqual(writes, ['true', 'false']);
});
