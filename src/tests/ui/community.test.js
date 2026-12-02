const assert = require('node:assert/strict');
const { page, test } = require('./harness');

function open({ offline = false, language = 'en', opened = !offline } = {}) {
    const requests = [];
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/main.js'],
        backend: { handle(command, payload) {
            requests.push({ command, payload });
            if (command === 'get-settings') return { playerName: 'Player', language, offline };
            if (command === 'open-community') return opened;
            return null;
        } }
    });
    return { ...view, id: name => view.document.getElementById(name), requests };
}

test('community: both buttons request the fixed native action and leave the page selected', async () => {
    const view = open();
    await view.clock.advance(0);
    const { id } = view;
    const community = id('community');
    const sidebar = view.document.querySelector('.sidebar');
    assert.deepEqual(sidebar.querySelectorAll('.nav-item').slice(-3).map(button => button.id),
        ['community', 'settings', 'support']);

    community.click();
    await view.clock.advance(0);
    assert.equal(id('game-page').hidden, false);
    assert.equal(community.hasAttribute('aria-current'), false);

    id('support').click();
    await view.clock.advance(0);
    const panels = id('support-page').querySelectorAll('.panel');
    assert.equal(panels[0].querySelector('h2').textContent, 'Diagnostics');
    assert.equal(panels[1].querySelector('h2').textContent, 'Community');
    assert.equal(panels[1].querySelector('p').textContent,
        'Ask questions and find head-to-head opponents in The Show PC Community on Discord.');
    assert.equal(panels[1].querySelector('button'), id('open-community'));
    id('open-community').click();
    await view.clock.advance(0);
    assert.equal(id('support-page').hidden, false);
    assert.equal(id('support').getAttribute('aria-current'), 'page');
    assert.deepEqual(view.requests.filter(item => item.command === 'open-community'), [
        { command: 'open-community', payload: null },
        { command: 'open-community', payload: null }
    ]);
});

test('community: sidebar focus can activate the button while shoulder buttons cycle pages', async () => {
    const view = open();
    await view.clock.advance(0);
    const { id, window } = view;
    const nav = window.FocusNav;
    const community = id('community');
    assert.ok(community, 'the Community button is present');
    const rect = (left, top) => ({ left, top, width: 120, height: 36, right: left + 120, bottom: top + 36 });
    const sidebarItems = [id('show23'), community, id('settings'), id('support')];
    nav.setRectSource(element => {
        const index = sidebarItems.indexOf(element);
        return index === -1 ? rect(220, 0) : rect(0, index * 44);
    });

    id('show23').focus();
    nav.press('ArrowDown', 'key');
    assert.equal(view.document.activeElement.id, 'community');
    nav.press('Enter', 'key');
    await view.clock.advance(0);
    assert.equal(view.document.activeElement.id, 'community');
    assert.equal(id('game-page').hidden, false);

    nav.section(1);
    assert.equal(view.document.activeElement.id, 'settings');
    assert.equal(id('settings-page').hidden, false);
    await view.clock.advance(0);
    assert.equal(view.requests.filter(item => item.command === 'open-community').length, 1);
});

test('community: a refusal in Offline mode shows a message', async () => {
    const view = open({ offline: true });
    await view.clock.advance(0);
    assert.ok(view.id('community'), 'the Community button stays available in Offline mode');
    view.id('community').click();
    await view.clock.advance(0);
    assert.deepEqual(view.toasts.at(-1), ['Turn off Offline mode to open Discord.', 'error']);
});

test('community: an empty bridge reply shows a browser error', async () => {
    const view = open({ opened: {} });
    await view.clock.advance(0);
    view.id('community').click();
    await view.clock.advance(0);
    assert.deepEqual(view.toasts.at(-1), ['Could not open Discord in your browser.', 'error']);
});

test('community: every launcher language labels both buttons and localizes the panel', async () => {
    const labels = {
        en: ['Community', 'Open Discord'],
        fr: ['Communauté', 'Ouvrir Discord'],
        es: ['Comunidad', 'Abrir Discord'],
        ru: ['Сообщество', 'Открыть Discord']
    };
    for (const [language, [community, openDiscord]] of Object.entries(labels)) {
        const view = open({ language });
        await view.clock.advance(0);
        assert.ok(view.id('community'), 'the Community button is present');
        for (const [id, label] of [['community', community], ['open-community', openDiscord]]) {
            assert.equal(view.id(id).textContent.trim(), label);
            assert.equal(view.id(id).getAttribute('aria-label'), label);
        }
        assert.equal(view.document.querySelector('[data-i18n="support.community"]').textContent, community);
        const description = view.document.querySelector('[data-i18n="support.communityText"]').textContent;
        assert.match(description, /The Show PC Community.*Discord|Discord.*The Show PC Community/);
        if (language !== 'en') assert.doesNotMatch(description, /Ask questions/);
    }
});
