const assert = require('node:assert/strict');
const { page, test } = require('./harness');

const expected = {
    en: {
        title: "Playing with keyboard and mouse",
        intro: "A controller works best. These keys work right now:",
        button: "In the game",
        key: "On your PC",
        layout: "Letters are for a US keyboard. On other keyboards, press the key in the same place.",
        rows: [
            ['✕', 'Enter or Space'], ['○', 'C'], ['△', 'I'], ['□', 'Left mouse button'],
            ['Options', 'Esc'], ['L1 / R1', 'Q / E'], ['L2 / R2', 'R / Right mouse button'], ['L3 / R3', 'Shift / Ctrl'],
            ['D-pad', 'Arrow keys'], ['Left stick', 'W A S D'], ['Right stick', 'T F G H'],
            ['Touchpad left / right', 'Backspace / Tab']
        ]
    },
    es: {
        title: "Jugar con teclado y ratón",
        intro: "Con mando se juega mejor. Estas teclas funcionan ahora mismo:",
        button: "En el juego",
        key: "En tu PC",
        layout: "Las letras son las de un teclado de EE. UU. En otros teclados, pulsa la tecla que está en el mismo sitio.",
        rows: [
            ['✕', 'Intro o Espacio'], ['○', 'C'], ['△', 'I'], ['□', 'Botón izquierdo del ratón'],
            ['Options', 'Esc'], ['L1 / R1', 'Q / E'], ['L2 / R2', 'R / Botón derecho del ratón'], ['L3 / R3', 'Shift / Ctrl'],
            ['Cruceta', 'Teclas de flecha'], ['Stick izquierdo', 'W A S D'], ['Stick derecho', 'T F G H'],
            ['Panel táctil: izquierda / derecha', 'Retroceso / Tab']
        ]
    },
    fr: {
        title: "Jouer au clavier et à la souris",
        intro: "La manette reste le meilleur choix. Ces touches fonctionnent dès maintenant :",
        button: "Dans le jeu",
        key: "Sur votre PC",
        layout: "Les lettres sont celles d'un clavier américain. Sur un autre clavier, appuyez sur la touche située au même endroit.",
        rows: [
            ['✕', 'Entrée ou Espace'], ['○', 'C'], ['△', 'I'], ['□', 'Bouton gauche de la souris'],
            ['Options', 'Esc'], ['L1 / R1', 'Q / E'], ['L2 / R2', 'R / Bouton droit de la souris'], ['L3 / R3', 'Shift / Ctrl'],
            ['Croix directionnelle', 'Touches fléchées'], ['Stick gauche', 'W A S D'], ['Stick droit', 'T F G H'],
            ['Pavé tactile gauche / droite', 'Retour arrière / Tab']
        ]
    },
    ru: {
        title: "Игра с клавиатурой и мышью",
        intro: "Удобнее всего играть с геймпадом. Сейчас работают эти клавиши:",
        button: "В игре",
        key: "На ПК",
        layout: "Буквы указаны для американской клавиатуры. Если у вас другая раскладка, нажимайте клавиши в тех же местах.",
        rows: [
            ['✕', 'Enter или Пробел'], ['○', 'C'], ['△', 'I'], ['□', 'Левая кнопка мыши'],
            ['Options', 'Esc'], ['L1 / R1', 'Q / E'], ['L2 / R2', 'R / Правая кнопка мыши'], ['L3 / R3', 'Shift / Ctrl'],
            ['Крестовина', 'Стрелки'], ['Левый стик', 'W A S D'], ['Правый стик', 'T F G H'],
            ['Сенсорная панель: слева / справа', 'Backspace / Tab']
        ]
    }
};

async function open() {
    const settings = { language: 'en', lastGame: 'show26' };
    const games = ['show20', 'show21', 'show22', 'show23', 'show24', 'show24intl', 'fixture', 'show26'];
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/launcher-update.js', 'app/main.js'],
        backend: { handle(command, payload) {
            if (command === 'get-settings') return settings;
            if (command === 'save-setting') {
                settings[payload.key] = payload.value;
                return true;
            }
            if (command === 'get-games') return games.map(key => ({
                key, features: { preview: key === 'show26' },
                commands: { status: 'get-' + key, playStatus: 'get-' + key + '-play' }
            }));
            return null;
        } }
    });
    await view.clock.advance(0);
    const id = name => view.document.getElementById(name);
    return { ...view, id, games, panel: id('show26-keys') };
}

test('Keyboard list: closed initially and visible only on the Show 26 game page', async () => {
    const { id, clock, games, panel } = await open();
    assert.equal(panel.tagName, 'DETAILS');
    assert.equal(panel.hidden, false);
    assert.equal(panel.open, false);
    assert.ok(id('game-page').contains(panel));
    panel.querySelector('summary').click();
    assert.equal(panel.open, true);
    for (const game of games) {
        id(game).click();
        await clock.advance(0);
        assert.equal(panel.hidden, game !== 'show26', game);
    }
});

test('Keyboard list: all four languages update the open table and its surrounding text', async () => {
    const { id, clock, window, panel } = await open();
    panel.querySelector('summary').click();
    const text = selector => [...panel.querySelectorAll(selector)].map(node => node.textContent);
    for (const [language, words] of Object.entries(expected)) {
        if (language !== 'en') {
            id('language').value = language;
            id('language').dispatchEvent(new window.Event('change'));
            await clock.advance(0);
        }
        assert.equal(panel.open, true);
        assert.deepEqual(text('summary'), [words.title]);
        assert.deepEqual(text('p'), [words.intro, words.layout]);
        assert.deepEqual(text('thead th[scope="col"]'), [words.button, words.key]);
        const rows = [...panel.querySelectorAll('tbody tr')];
        assert.deepEqual(rows.map(row => [row.querySelector('th[scope="row"]').textContent,
            row.querySelector('td').textContent]), words.rows, language);
        assert.deepEqual([...panel.querySelectorAll('[role="img"]')].map(node => node.getAttribute('aria-label')),
            ['Cross', 'Circle', 'Triangle', 'Square']);
        assert.deepEqual(text('kbd'), [
            ...words.rows[0][1].split(' ').filter((_, index) => index !== 1),
            'C', 'I', 'Esc', 'Q', 'E', 'R', 'Shift', 'Ctrl', words.rows[8][1],
            'W', 'A', 'S', 'D', 'T', 'F', 'G', 'H', words.rows[11][1].split(' / ')[0], 'Tab'
        ]);
        assert.doesNotMatch(panel.textContent, /keys\.|\{[ab]\}/);
    }
});
