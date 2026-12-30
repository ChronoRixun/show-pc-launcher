const assert = require('node:assert/strict');
const { page, test } = require('./harness');

const expected = {
    en: {
        controls: "Controls",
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
        controls: "Controles",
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
        controls: "Commandes",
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
        controls: "Управление",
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

// Shows 20 to 24 share one engine and one table: [Enter in Show 26, Enter here, note, keys, touchpad].
const older = {
    "en": [
        "Watch out: here, Enter is ✕. In the older games it's Options.",
        "Watch out: here, Enter is Options. In MLB The Show 26 it's ✕.",
        "These are the keys as they come. If you've changed them yourself, yours count.",
        [
            "Space",
            "C",
            "E",
            "F",
            "Enter",
            "Q / G",
            "Right mouse button / Left mouse button",
            "Left Shift / V",
            "Arrow keys or mouse wheel (left and right)",
            "W A S D",
            "I J K L",
            "Tab"
        ],
        "Touchpad"
    ],
    "es": [
        "Atención: aquí, Intro es ✕. En los juegos anteriores es Options.",
        "Atención: aquí, Intro es Options. En MLB The Show 26 es ✕.",
        "Estas son las teclas predeterminadas. Si las has cambiado, se usan las que elegiste.",
        [
            "Espacio",
            "C",
            "E",
            "F",
            "Intro",
            "Q / G",
            "Botón derecho del ratón / Botón izquierdo del ratón",
            "Mayús izquierda / V",
            "Teclas de flecha o rueda del ratón (izquierda y derecha)",
            "W A S D",
            "I J K L",
            "Tab"
        ],
        "Panel táctil"
    ],
    "fr": [
        "Attention : ici, Entrée correspond à ✕. Dans les jeux plus anciens, c'est Options.",
        "Attention : ici, Entrée correspond à Options. Dans MLB The Show 26, c'est ✕.",
        "Ce sont les touches d'origine. Si vous les avez modifiées, ce sont les vôtres qui comptent.",
        [
            "Espace",
            "C",
            "E",
            "F",
            "Entrée",
            "Q / G",
            "Bouton droit de la souris / Bouton gauche de la souris",
            "Maj gauche / V",
            "Touches fléchées ou molette de la souris (gauche et droite)",
            "W A S D",
            "I J K L",
            "Tab"
        ],
        "Pavé tactile"
    ],
    "ru": [
        "Внимание: здесь Enter — это ✕. В более ранних играх это Options.",
        "Внимание: здесь Enter — это Options. В MLB The Show 26 это ✕.",
        "Здесь указаны клавиши по умолчанию. Если вы изменили назначение клавиш, действуют ваши настройки.",
        [
            "Пробел",
            "C",
            "E",
            "F",
            "Enter",
            "Q / G",
            "Правая кнопка мыши / Левая кнопка мыши",
            "Левый Shift / V",
            "Стрелки или колесо мыши (влево и вправо)",
            "W A S D",
            "I J K L",
            "Tab"
        ],
        "Сенсорная панель"
    ]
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
    return { ...view, id, games, panel: id('game-keys') };
}

test('Keyboard list: closed at first, on every own game with a known table', async () => {
    const { id, clock, games, panel } = await open();
    assert.equal(panel.tagName, 'DETAILS');
    assert.equal(panel.hidden, false);
    assert.equal(panel.open, false);
    assert.ok(id('game-settings-page').contains(panel), 'in the settings of the game, not on its page');
    const boxes = [...id('game-settings-page').querySelectorAll('.panel')].map(box => box.id);
    assert.equal(boxes.indexOf('game-keys'), boxes.indexOf('game-settings-graphics') + 1, 'right below Graphics');
    panel.querySelector('summary').click();
    assert.equal(panel.open, true);
    for (const game of games) {
        id(game).click();
        await clock.advance(0);
        assert.equal(panel.hidden, game === 'fixture', game);
        if (game === 'fixture') continue;
        const row = [...panel.querySelectorAll('tbody tr')].find(line => /Enter/.test(line.textContent));
        assert.equal(row.querySelector('th').textContent, game === 'show26' ? '✕' : 'Options', game);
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
        assert.deepEqual(text('summary'), [words.controls]);
        assert.deepEqual(text('h3'), [words.title]);
        assert.deepEqual(text('p'), [words.intro, older[language][0], words.layout]);
        assert.deepEqual(text('thead th[scope="col"]'), [words.button, words.key]);
        const rows = [...panel.querySelectorAll('tbody tr')];
        assert.deepEqual(rows.map(row => [row.querySelector('th[scope="row"]').textContent,
            row.querySelector('td').textContent]), words.rows, language);
        assert.deepEqual([...panel.querySelectorAll('[role="img"]')].map(node => node.getAttribute('aria-label')),
            { en: ['Cross', 'Circle', 'Triangle', 'Square'], fr: ['croix', 'rond', 'triangle', 'carré'],
                es: ['cruz', 'círculo', 'triángulo', 'cuadrado'],
                ru: ['крестик', 'кружок', 'треугольник', 'квадрат'] }[language]);
        assert.equal(panel.querySelector('.square').textContent, '□');
        assert.deepEqual(text('kbd'), [
            ...words.rows[0][1].split(' ').filter((_, index) => index !== 1),
            'C', 'I', 'Esc', 'Q', 'E', 'R', 'Shift', 'Ctrl', words.rows[8][1],
            'W', 'A', 'S', 'D', 'T', 'F', 'G', 'H', words.rows[11][1].split(' / ')[0], 'Tab'
        ]);
        assert.doesNotMatch(panel.textContent, /keys\.|\{[ab]\}/);

        id('show23').click();
        await clock.advance(0);
        const [, enter, note, keys, touchpad] = older[language];
        assert.deepEqual(text('p'), [words.intro, enter, note + ' ' + words.layout]);
        assert.deepEqual(text('tbody td'), keys, language);
        assert.deepEqual(text('tbody th'), ['✕', '○', '△', '□', 'Options', 'L1 / R1', 'L2 / R2', 'L3 / R3',
            words.rows[8][0], words.rows[9][0], words.rows[10][0], touchpad]);
        assert.doesNotMatch(panel.textContent, /keys\.|\{[ab]\}/);
        id('show26').click();
        await clock.advance(0);
    }
});

test('Keyboard list: pad and keyboard scroll the page across the Russian table before leaving it', async () => {
    const { id, clock, window, panel } = await open();
    id('language').value = 'ru';
    id('language').dispatchEvent(new window.Event('change'));
    await clock.advance(0);
    id('game-settings-open').click();
    await clock.advance(0);
    const summary = panel.querySelector('summary');
    summary.click();
    const table = panel.querySelector('table');
    const content = id('content');
    const nav = window.FocusNav;
    const rect = (top, height) => ({ top, bottom: top + height, left: 0, right: 350, width: 350, height });
    content.clientHeight = 300;
    content.scrollHeight = 1200;
    content.scrollTop = 0;
    content.scrollBy = ({ top }) => { content.scrollTop += top; };
    nav.setRectSource(node => {
        if (node === content) return rect(0, 300);
        if (node === summary) return rect(10 - content.scrollTop, 30);
        if (node === table) return rect(50 - content.scrollTop, 600);
        if (node === id('cover-choose')) return rect(800 - content.scrollTop, 40);
        return rect(0, 0);
    });
    summary.focus();
    nav.press('ArrowDown', 'pad');
    assert.equal(viewFocus(), table);
    for (let i = 0; i < 3; i++) nav.press('ArrowDown', 'pad');
    assert.equal(content.scrollTop, 360);
    assert.equal(viewFocus(), table);
    nav.press('ArrowDown', 'pad');
    assert.equal(viewFocus(), id('cover-choose'));
    nav.press('ArrowUp', 'key');
    assert.equal(viewFocus(), table);
    for (let i = 0; i < 3; i++) nav.press('ArrowUp', 'key');
    assert.equal(content.scrollTop, 0);
    nav.press('ArrowUp', 'key');
    assert.equal(viewFocus(), summary);
    function viewFocus() { return window.document.activeElement; }
});
