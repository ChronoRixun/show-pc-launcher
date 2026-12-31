(() => {
    'use strict';

    const $ = id => document.getElementById(id);
    const run = (command, data) => window.executeCommand(command, data);
    const t = (key, values) => window.LauncherI18n.t(key, values);
    const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
    const pages = { game: 'game-page', setup: 'setup', mods: 'mods-panel', gameSettings: 'game-settings-page', versus: 'versus-panel', outside: 'outside-page', settings: 'settings-page', support: 'support-page' };
    const gamePages = new Set(['game', 'setup', 'mods', 'gameSettings', 'versus']);
    // The Show 23 tile as a launcher without get-games describes it; get-show23 and its companions stay as its names.
    const show23Game = {
        key: 'show23', displayName: 'MLB The Show 23', titleId: 'CUSA35521', playableVersion: '1.00', updateVersion: '1.21',
        art: { card: 'show23-card.png', banner: 'show23-banner.png', thumb: 'show23-thumb.png' },
        features: { cardImport: true, mods: true, unlockAllCards: true, removeCopy: true, versions: true, matchData: true, versus: false, setupPackages: true },
        commands: {
            status: 'get-show23', setup: 'setup-show23', setupStatus: 'get-setup-inputs', cancelSetup: 'cancel-setup',
            play: 'play-show23', playStatus: 'get-play', stopPlay: 'stop-play', verify: 'verify-show23',
            verifyStatus: 'get-verify', repair: 'repair-runtime', changeRuntime: 'change-runtime',
            runtimeStatus: 'get-runtime-repair'
        }
    };
    const state = {
        page: 'game', settings: {}, parts: {}, games: [], tiles: {}, current: '',
        confirmingClose: false, location: 'installed', startup: {},
        checking: false, savingChannel: false, maximized: false, diagnostics: '',
        supportLogPath: '', savingLogs: false, planningLogs: false, lastSetupGame: '',
        // The one-time Discord presence notice, shown after Play until the player dismisses it.
        presenceNotice: false,
        // The administrator notice stays dismissed for this run only; the next start shows it again.
        administratorNoticeDismissed: false,
        updateBar: null
    };

    // Everything a game tile owns. Each tile keeps its own state while another one is shown.
    function newTile(desc) {
        return {
            desc, page: 'game', game: {}, play: {}, cards: {}, mods: null,
            followingPlay: false, startingPlay: false, followingRuntime: false, nameSaveFailed: false,
            sourceKind: 'folder', inputs: { base: '', update: '', install: '' },
            setupBusy: false, setupView: 'picker', setupReply: null, setupDetails: '', cancelRequested: false,
            startingCards: false, followingCards: false, repairing: false, watchingRepair: false,
            verifying: false, verifyFindings: [], gameStatus: '', results: { repair: '', update: '' },
            gameUpdate: null, checkingUpdate: false, updateStatus: ''
        };
    }

    function describe(game) {
        const legacy = game.key === show23Game.key ? show23Game : {};
        return {
            ...legacy, ...game,
            art: { ...(legacy.art || {}), ...(game.art || {}) },
            features: { ...(legacy.features || {}), ...(game.features || {}) },
            commands: { ...(legacy.commands || {}), ...(game.commands || {}) },
            displayName: game.displayName || legacy.displayName || game.key,
            updateVersion: game.updateVersion ?? show23Game.updateVersion
        };
    }

    const cur = () => state.tiles[state.current];
    const windowsOnly = tile => tile.desc.key === 'show26' && tile.desc.wine === true;
    const isCurrent = tile => tile === cur();
    const tiles = () => state.games.map(game => state.tiles[game.key]);
    // Shows 21 and 22 have cards only with a set that brings its own server; their offline sets have none.
    const cardsComeWithServer = tile => ['show21', 'show22'].includes(tile.desc.key);
    // That server builds its cards from the disc at its first start: said when it takes more than ten seconds.
    const longFirstServerStart = tile => cardsComeWithServer(tile) && tile.serverPolls > 40;
    const phaseActive = tile => !!(tile.play.phase && tile.play.phase !== 'idle');
    const playPhaseKey = phase => phase === 'editionOriginals' ? 'originals.checking' : 'play.' + phase;
    const cardsSupported = tile => tile.cards.supported ?? (tile.desc.key === show23Game.key);
    // Show 20's cards never report pictures, and Show 21's importer downloads none; Show 22's follows its descriptor.
    const cardsWithoutPictures = tile => ['show20', 'show21'].includes(tile.desc.key) || tile.desc.features.cardPictures === false;
    const cardListOnly = tile => cardsComeWithServer(tile) && cardsWithoutPictures(tile);
    const runtimeActionId = (desc, id) => id + '-' + desc.key;

    function make(tag, classes, text) {
        const el = document.createElement(tag);
        if (classes) el.className = classes;
        if (text) el.textContent = text;
        return el;
    }

    function status(id, text) {
        $(id).textContent = text || '';
        $(id).hidden = !text;
    }

    function bind(id, event, callback) {
        $(id).addEventListener(event, async e => {
            try {
                await callback(e);
            } catch (error) {
                console.error(error);
                window.showToast(t('support.error'), 'error');
            }
        });
    }

    function showPage(page, focusId) {
        if (page !== 'game') setGameMore(false);
        state.page = page;
        const gamePage = gamePages.has(page);
        if (gamePage && cur()) cur().page = page;
        for (const [name, id] of Object.entries(pages)) $(id).hidden = name !== page;
        // Keep sub-view visibility explicit so navigation and tests can track the hero.
        $('home-hero').hidden = page !== 'game';
        for (const button of document.querySelectorAll('[data-page]')) {
            const active = button.dataset.page === 'outside' ? page === 'outside' && button.dataset.game === window.OutsideView?.current() :
                button.dataset.game ? gamePage && button.dataset.game === state.current : button.dataset.page === page;
            button.classList.toggle('active', active);
            if (active) button.setAttribute('aria-current', 'page');
            else button.removeAttribute('aria-current');
        }
        $('content').scrollTop = 0;
        mountGameUpdates();
        if (page === 'game') paintHomeRuntime(cur());
        if (page === 'gameSettings') refreshGameGraphics(cur()).catch(console.error);
        if (focusId) $(focusId).focus();
    }

    function setRadio(id, choice) {
        for (const button of $(id).querySelectorAll('[data-choice]')) {
            const selected = button.dataset.choice === choice;
            button.classList.toggle('on', selected);
            button.setAttribute('aria-checked', String(selected));
            button.setAttribute('tabindex', selected ? '0' : '-1');
        }
    }

    function channelText() {
        return t(state.settings.channel === 'beta' ? 'updateChannel.betaFooter' : 'updateChannel.stableFooter');
    }

    // ---- games list ----

    function artPath(name) {
        return './assets/img/' + name;
    }

    function retina(name) {
        return name.replace(/(\.[a-z0-9]+)$/i, '-2x$1');
    }

    // A game without art: its first letter and, for a numbered title, the number ("MLB The Show 24" is M24).
    function initials(name) {
        const words = String(name || '?').split(/\s+/).filter(Boolean);
        const number = words.length > 1 && /^\d+$/.test(words[words.length - 1]) ? words[words.length - 1] : '';
        if (number) return (words[0][0] + number).toUpperCase();
        return words.slice(0, 2).map(word => word[0]).join('').toUpperCase();
    }

    function originalsStatus(game) {
        return game.originals?.busy ? 'originals.checking' :
            game.originals?.state === 'missing' ? 'originals.needed' : '';
    }

    function tileSummary(tile) {
        if (windowsOnly(tile)) return { tone: 'warn', key: 'show26.windowsOnly' };
        if (tile.choosingInstall && tile.verifying) return { tone: 'accent', key: 'common.verifying' };
        const game = tile.game;
        if (phaseActive(tile)) return { tone: 'accent', key: playPhaseKey(tile.play.phase) };
        const originals = originalsStatus(game);
        if (originals) return { tone: 'warn', key: originals };
        if (game.ready) return { tone: 'ok', key: 'game.ready' };
        if (game.setUp) return { tone: 'ok', key: 'inPlace.gameSetUp' };
        if (game.gameMissing) return { tone: 'warn', key: 'inPlace.gameMissing' };
        if (game.setUp === undefined && tile.desc.state) {
            const known = { playing: ['accent', 'play.playing'], setUp: ['ok', 'inPlace.gameSetUp'],
                missing: ['warn', 'inPlace.gameMissing'], settingUp: ['accent', 'setup.settingUp'] }[tile.desc.state];
            if (known) return { tone: known[0], key: known[1] };
        }
        return { tone: 'warn', key: 'game.notReady' };
    }

    // A game's small picture in the list, or letters when it has none.
    function navThumb(file, letters, own = false) {
        if (!file && !own) {
            const blank = make('span', 'nav-thumb nav-thumb-blank', letters);
            blank.setAttribute('aria-hidden', 'true');
            return blank;
        }
        const thumb = make('img', 'nav-thumb');
        if (file) {
            thumb.setAttribute('src', artPath(file));
            thumb.setAttribute('srcset', artPath(retina(file)) + ' 2x');
        }
        thumb.setAttribute('alt', '');
        thumb.setAttribute('draggable', 'false');
        return thumb;
    }

    let coverVersion = 0;

    function paintCover(tile, button = $(tile.desc.key)) {
        const desc = tile.desc;
        const url = desc.ownCover && !tile.coverUnavailable ? '/covers/' + desc.key + '.jpg?v=' + (tile.coverVersion || 0) : '';
        function picture(img, original, blank) {
            img.onerror = null;
            img.hidden = !url && !original;
            if (blank) blank.hidden = !img.hidden;
            if (url) {
                img.removeAttribute('srcset');
                img.onerror = () => {
                    if (tile.desc !== desc || img.getAttribute('src') !== url) return;
                    tile.coverUnavailable = true;
                    if (tile.coverResult === 'saved') tile.coverResult = '';
                    paintCover(tile);
                };
                img.setAttribute('src', url);
            } else if (original) {
                img.setAttribute('src', artPath(original));
                img.setAttribute('srcset', artPath(retina(original)) + ' 2x');
            } else img.removeAttribute('src');
        }
        const neutral = button.querySelector('.nav-thumb-blank');
        let thumb = button.querySelector('img.nav-thumb');
        if (neutral) {
            neutral.hidden = !!url;
            if (!url) {
                thumb?.remove();
                thumb = null;
            } else if (!thumb) {
                thumb = navThumb('', '', true);
                button.appendChild(thumb);
            }
        }
        if (thumb) picture(thumb, desc.art.thumb || desc.art.card);
        if (!isCurrent(tile)) return;
        const card = $('hero-card');
        card.classList.toggle('own-cover', !!url);
        const blank = $('hero-card-blank');
        blank.textContent = desc.art.card ? '' : initials(desc.displayName);
        picture(card, desc.art.card, blank);
        paintCoverSettings(tile);
    }

    function paintCoverSettings(tile) {
        const reset = $('cover-reset');
        if (!tile.desc.ownCover && document.activeElement === reset) $('cover-choose').focus();
        reset.hidden = !tile.desc.ownCover;
        status('cover-result', tile.coverResult ? t('cover.' + tile.coverResult) : '');
    }

    async function changeCover(tile, file) {
        if (tile.coverBusy) return;
        tile.coverBusy = true;
        tile.coverResult = '';
        paintCoverSettings(tile);
        try {
            const data = { game: tile.desc.key };
            if (file) {
                if (file.size > 20 * 1024 * 1024) {
                    tile.coverResult = 'tooBig';
                    return;
                }
                tile.coverResult = 'unreadable';
                data.jpeg = await window.OwnCover.encode(file);
                if (!data.jpeg) return;
            }
            tile.coverResult = 'failed';
            if (await run(file ? 'save-cover' : 'remove-cover', data) !== true) return;
            tile.desc.ownCover = !!file;
            tile.coverUnavailable = false;
            tile.coverVersion = ++coverVersion;
            tile.coverResult = file ? 'saved' : 'restored';
            paintCover(tile);
        } catch {
            // The pending result already describes the stage that failed.
        } finally {
            tile.coverBusy = false;
            if (isCurrent(tile)) paintCoverSettings(tile);
        }
    }

    // The console a game's PC version comes from ("PS4"): its own data says it; no tag without it.
    function consoleTag(desc) {
        const tag = make('span', 'console-tag', desc.console || '');
        tag.hidden = !desc.console;
        return tag;
    }

    // Outside games have their own page and commands (outside-view.js); here they are only names in the list.
    function outsideGame(desc) {
        const button = make('button', 'nav nav-item nav-game');
        button.type = 'button';
        button.id = desc.key;
        button.dataset.page = 'outside';
        button.dataset.game = desc.key;
        button.appendChild(navThumb(desc.art.thumb, 'M' + (/(\d+)/.exec(desc.displayName) || ['', ''])[1]));
        const label = make('span', 'nav-game-text');
        label.appendChild(make('span', 'nav-label', desc.displayName));
        const line = make('span', 'nav-game-line');
        line.appendChild(consoleTag(desc));
        const by = make('span', 'nav-outside', t('outside.by', { author: desc.outside.author }));
        by.dataset.author = desc.outside.author; // for paintSettings, after a change of language
        line.appendChild(by);
        label.appendChild(line);
        button.appendChild(label);
        button.addEventListener('click', () => {
            const opened = window.OutsideView.open(desc.key);
            showPage('outside');
            opened.catch(error => {
                console.error(error);
                window.showToast(t('support.error'), 'error');
            });
        });
        return button;
    }

    function renderGameList() {
        const list = $('game-list');
        list.textContent = '';
        const several = state.games.length > 1;
        // Outside games stand among ours in the order of the years.
        const year = desc => Number((/(\d+)/.exec(desc.displayName) || [])[1] || Infinity);
        const others = [...(window.OutsideView?.games() || [])].sort((a, b) => year(a) - year(b));
        for (const desc of state.games) {
            while (others.length && year(others[0]) < year(desc)) list.appendChild(outsideGame(others.shift()));
            const button = make('button', 'nav nav-item nav-game');
            button.type = 'button';
            button.id = desc.key;
            button.dataset.page = 'game';
            button.dataset.game = desc.key;
            // The sidebar uses the small thumb drawn for it, else the card scaled down.
            button.appendChild(navThumb(desc.art.thumb || desc.art.card, initials(desc.displayName)));
            paintCover(state.tiles[desc.key], button);
            const label = make('span', 'nav-game-text');
            label.appendChild(make('span', 'nav-label', desc.displayName));
            if (desc.console) {
                const line = make('span', 'nav-game-line');
                line.appendChild(consoleTag(desc));
                label.appendChild(line);
            }
            const cardStatus = make('span', 'nav-card-status');
            cardStatus.hidden = true;
            label.appendChild(cardStatus);
            const updateStatus = make('span', 'nav-update-status');
            updateStatus.hidden = true;
            label.appendChild(updateStatus);
            button.appendChild(label);
            if (several) {
                const dot = make('i', 'dot nav-state');
                dot.setAttribute('aria-hidden', 'true');
                button.appendChild(dot);
            }
            button.addEventListener('click', async () => {
                try {
                    await selectGame(desc.key);
                } catch (error) {
                    console.error(error);
                    window.showToast(t('support.error'), 'error');
                }
            });
            list.appendChild(button);
        }
        for (const desc of others) list.appendChild(outsideGame(desc));
        const caption = several ? 'nav.games' : 'nav.caption';
        $('games-caption').setAttribute('data-i18n', caption);
        $('games-caption').textContent = t(caption);
        paintGameList();
        showPage(state.page);
    }

    function paintGameList() {
        for (const tile of tiles()) {
            const button = $(tile.desc.key);
            const dot = button && button.querySelector('.nav-state');
            const line = button && button.querySelector('.nav-card-status');
            const summary = tileSummary(tile);
            if (dot) dot.className = 'dot nav-state ' + summary.tone;
            if (line) {
                const card = tile.cards;
                const text = card.paused ? t('nav.cardsPaused') : !card.busy ? '' :
                    tile.game.cardChecks && card.operation === 'check' ? t('show26Cards.looking') :
                    tile.game.cardChecks && card.operation === 'verify' ? t('show26Cards.checking') :
                    tile.game.cardChecks && card.operation === 'repair' ?
                        t(card.verifying ? 'show26Cards.checking' : 'show26Cards.repairing') :
                    card.step === 'ratings' ? (card.ratingsTotal ? t('nav.ratingsProgress', {
                        page: card.ratingsPage, total: card.ratingsTotal
                    }) : t('nav.ratingsPreparing')) :
                    card.pictureTotal > 0 ? t('nav.cardPictures', { done: card.pictures, total: card.pictureTotal }) :
                    card.total ? t('nav.cardsProgress', card) : t('nav.cardsPreparing');
                line.textContent = text;
                line.hidden = !text;
                if (text) line.setAttribute('title', text);
                else line.removeAttribute('title');
            }
            if (button && (dot || line)) button.setAttribute('title', t(summary.key, { game: tile.desc.displayName }));
            const badge = button && button.querySelector('.nav-update-status');
            if (badge) {
                const update = gameUpdate(tile);
                const text = update ? t(update.kind === 'needsLauncher' ? 'nav.updateLauncher' : 'nav.updateAvailable') : '';
                if (badge.textContent !== text) badge.textContent = text;
                badge.hidden = !text;
                badge.classList.toggle('is-launcher', update?.kind === 'needsLauncher');
                if (update) badge.setAttribute('title', text + ' · ' + update.version);
                else badge.removeAttribute('title');
            }
        }
    }

    async function loadGames(preferred) {
        let listed = null;
        try { listed = await run('get-games'); }
        catch (error) { console.error(error); }
        const rows = (Array.isArray(listed) ? listed : []).filter(game => game && typeof game.key === 'string' && game.key);
        window.OutsideView?.setGames(rows.filter(game => game.outside));
        const games = rows.filter(game => !game.outside);
        state.games = (games.length ? games : [show23Game]).map(describe);
        const kept = state.tiles;
        state.tiles = {};
        for (const desc of state.games) {
            const tile = kept[desc.key] || newTile(desc);
            tile.desc = desc;
            if (tile.page === 'versus' && !desc.features.versus) tile.page = 'game';
            state.tiles[desc.key] = tile;
        }
        // Use the setup records in list order, independent of when runtime checks finish.
        state.current = (state.games.find(game => game.key === (preferred ?? state.current)) ||
            state.games.find(game => game.state === 'setUp') ||
            state.games.find(game => game.key === show23Game.key) || state.games[0]).key;
        renderGameList();
        paintTile();
    }

    // Keep quick selections in order without delaying navigation or Play.
    let savingGame = Promise.resolve();
    function rememberGame(key) {
        savingGame = savingGame.then(() => run('save-setting', { key: 'lastGame', value: key })).catch(console.error);
    }

    async function selectGame(key, { remember = true } = {}) {
        const tile = state.tiles[key];
        if (!tile) return;
        if (remember) rememberGame(key);
        if (key === state.current) {
            await returnHome();
            return;
        }
        setGameMore(false);
        state.current = key;
        paintTile();
        const page = tile.page || 'game';
        showPage(page);
        if (page === 'mods') window.ModsView.render(key);
        if (page === 'versus') window.VersusView?.open(key).catch(console.error);
        await gameState(tile);
    }

    // Paints what belongs to the shown tile and is not repainted on every status poll.
    function paintTile() {
        const tile = cur();
        if (!tile) return;
        const desc = tile.desc;
        const hero = $('home-hero');
        hero.dataset.game = desc.key;
        hero.classList.toggle('no-banner', !desc.art.banner);
        hero.style.backgroundImage = desc.art.banner ? 'url("' + artPath(desc.art.banner) + '")' : '';
        if (desc.art.banner) {
            hero.style.backgroundImage = 'image-set(url("' + artPath(desc.art.banner) + '") 1x, url("' +
                artPath(retina(desc.art.banner)) + '") 2x)';
        }
        paintCover(tile);
        $('hero-title').textContent = desc.displayName;
        $('game-console').textContent = desc.console || '';
        $('game-console').hidden = !desc.console;
        paintAboutPort(desc);
        paintKeyboardList();
        $('setup-back').textContent = desc.displayName;
        $('mods-back').textContent = desc.displayName;
        $('game-settings-back').textContent = desc.displayName;
        $('versus-back').textContent = desc.displayName;
        $('mods').hidden = !(desc.features.mods || desc.features.rosterSaves);
        $('match-data-open').dataset.game = desc.key;
        window.VersusView?.tile(desc, state.settings.playerName).catch(console.error);
        status('game-status', tile.gameStatus);
        showChecklist(tile.verifyFindings, 'game-verify-findings', 'game-verification');
        renderPlayResult();
        paintSetup();
        paintHome();
        if (state.page === 'support') refreshSupportLogs();
    }

    // ---- home ----

    function paintStarLine(element, open, launcher = false) {
        element.classList.add('star-line');
        element.innerHTML = '<span></span> <span class="star-link"><svg class="icon" aria-hidden="true" viewBox="0 0 24 24">' +
            '<use href="#icon-star"></use></svg> <button type="button" class="update-link"></button></span>';
        element.querySelector('span').textContent = t(launcher ? 'about.launcher' : 'about.port');
        const link = element.querySelector('button');
        link.textContent = t('about.star');
        link.addEventListener('click', open);
    }
    window.paintStarLine = paintStarLine;

    async function openProject(game, base = false) {
        if (await run('open-project', { game, base }) === false)
            window.showToast(t('about.failed'), 'error');
    }

    function paintAboutPort(desc) {
        $('about-port').hidden = !desc.author || !!desc.ownAboutPanel;
        if ($('about-port').hidden) return;
        $('about-author').textContent = t('about.credit', { game: desc.displayName, author: desc.author });
        const base = $('about-base');
        base.hidden = !desc.base || !desc.baseAuthor;
        base.textContent = '';
        if (!base.hidden) {
            const [before, after] = t('about.base', { base: '{base}', baseAuthor: desc.baseAuthor }).split('{base}');
            const link = make('button', 'update-link', desc.base);
            link.type = 'button';
            link.addEventListener('click', () => openProject(desc.key, true));
            base.textContent = before;
            base.appendChild(link);
            base.appendChild(document.createTextNode(after));
        }
        paintStarLine($('about-star'), () => openProject(desc.key));
    }

    function setGameMore(open, restoreFocus = false) {
        const toggle = $('game-more');
        const menu = $('game-more-menu');
        const wasOpen = !menu.hidden;
        menu.hidden = !open;
        toggle.setAttribute('aria-expanded', String(open));
        if (open) Array.from(menu.querySelectorAll('button')).find(button => !button.hidden && !button.disabled)?.focus();
        else if (wasOpen && restoreFocus) toggle.focus();
    }

    function canOfferStartOver(tile) {
        return ['show20', 'show23', 'show24', 'show26'].includes(tile.desc.key) &&
            !windowsOnly(tile) && !tile.game.gameMissing && (tile.game.ready || tile.game.setUp) &&
            tile.game.startOver === true;
    }

    function startOverBusy(tile) {
        const game = tile.game;
        return tiles().some(owner => owner.startingOver) || game.startOverBusy || game.busy ||
            game.runtimeInUse || game.cardImporting || phaseActive(tile) || tile.startingPlay ||
            tile.setupBusy || tile.verifying || tile.startingCards || tile.cards.busy || tile.gameUpdate ||
            tile.repairing || state.startup.waiting || state.startup.deferred;
    }

    function paintStartOver(tile) {
        const button = $('start-over');
        button.hidden = !canOfferStartOver(tile);
        button.disabled = !!startOverBusy(tile);
        status('start-over-busy', !button.hidden && button.disabled ? t('startOver.busy') : '');
        const report = tile.startOverResult;
        const message = tile.startingOver ? t('startOver.running') : !report ? '' :
            report.status === 'error' ? report.error : t('startOver.' + report.status);
        $('start-over-result').hidden = !message;
        $('start-over-status').textContent = message || '';
        const folder = !tile.startingOver && ['done', 'error', 'unconfirmed'].includes(report?.status) ? report.folder : '';
        status('start-over-path', folder);
        $('start-over-folder').hidden = !folder;
        $('start-over-logs').hidden = tile.startingOver || report?.status !== 'unconfirmed';
    }

    async function startOver(tile) {
        if (!canOfferStartOver(tile) || startOverBusy(tile) || state.confirmingStartOver) return;
        setGameMore(false, true);
        state.confirmingStartOver = true;
        let choice;
        try {
            const variant = { show20: 'warning20', show24: 'warning24', show26: 'warning26' }[tile.desc.key] || 'warning';
            choice = await window.showMessageBox(t('startOver.title'),
                t('startOver.' + variant, { game: tile.desc.displayName }),
                [{ label: t('common.cancel'), cancel: true }, { label: t('startOver.confirm'), danger: true }]);
        } finally {
            state.confirmingStartOver = false;
        }
        if (choice !== 1 || !isCurrent(tile) || startOverBusy(tile)) return;
        tile.startingOver = true;
        paintHome();
        const payload = { game: tile.desc.key };
        let report;
        try {
            report = await run('start-over', payload);
            while (report?.status === 'running') {
                await sleep(250);
                report = await run('get-start-over', payload);
            }
        } finally {
            const finished = ['done', 'nothingToReset', 'error', 'busy', 'unavailable', 'unconfirmed'];
            tile.startOverResult = finished.includes(report?.status) ? report : { status: 'unconfirmed' };
            tile.startingOver = false;
            paintHome();
            await gameState(tile);
        }
    }

    // The keys the engines come with. Shows 20 to 24 share one engine and one table, Show 26 has its own.
    function paintKeyboardList() {
        const key = cur()?.desc.key;
        const older = ['show20', 'show21', 'show22', 'show23', 'show24', 'show24intl'].includes(key);
        $('game-keys').hidden = !older && key !== 'show26';
        if ($('game-keys').hidden) return;
        const sign = (symbol, name) => `<span role="img" class="${name}" aria-label="${t('keys.' + name)}">${symbol}</span>`;
        const kbd = (...labels) => labels.map(label => `<kbd>${label}</kbd>`).join(' ');
        const or = (a, b) => t('keys.or').replace('{a}', a).replace('{b}', b);
        const rows = older ? [
            [sign('✕', 'cross'), kbd(t('keys.space'))],
            [sign('○', 'circle'), kbd('C')],
            [sign('△', 'triangle'), kbd('E')],
            [sign('□', 'square'), kbd('F')],
            ['Options', kbd(t('keys.enter'))],
            ['L1 / R1', kbd('Q') + ' / ' + kbd('G')],
            ['L2 / R2', t('keys.rightMouse') + ' / ' + t('keys.leftMouse')],
            ['L3 / R3', kbd(t('keys.leftShift')) + ' / ' + kbd('V')],
            [t('keys.dpad'), or(kbd(t('keys.arrows')), t('keys.wheel'))],
            [t('keys.leftStick'), kbd('W', 'A', 'S', 'D')],
            [t('keys.rightStick'), kbd('I', 'J', 'K', 'L')],
            [t('keys.touchpadOne'), kbd('Tab')]
        ] : [
            [sign('✕', 'cross'), or(kbd(t('keys.enter')), kbd(t('keys.space')))],
            [sign('○', 'circle'), kbd('C')],
            [sign('△', 'triangle'), kbd('I')],
            [sign('□', 'square'), t('keys.leftMouse')],
            ['Options', kbd('Esc')],
            ['L1 / R1', kbd('Q') + ' / ' + kbd('E')],
            ['L2 / R2', kbd('R') + ' / ' + t('keys.rightMouse')],
            ['L3', kbd('Shift')], // R3 is Ctrl in the engine; nobody has seen it work in the game yet
            [t('keys.dpad'), kbd(t('keys.arrows'))],
            [t('keys.leftStick'), kbd('W', 'A', 'S', 'D')],
            [t('keys.rightStick'), kbd('T', 'F', 'G', 'H')],
            [t('keys.touchpad'), kbd(t('keys.backspace')) + ' / ' + kbd('Tab')]
        ];
        $('game-key-rows').innerHTML = rows.map(([button, input]) =>
            `<tr><th scope="row">${button}</th><td>${input}</td></tr>`).join('');
        $('game-keys-enter').textContent = t(older ? 'keys.enterOlder' : 'keys.enter26');
        $('game-keys-note').textContent = (older ? t('keys.asTheyCome') + ' ' : '') + t('keys.layout');
    }

    function paintMovedInstall(tile) {
        const { movedFolder, folderMissing, localFolder } = tile.game;
        $('moved-install').hidden = !movedFolder;
        if (!movedFolder) return;
        $('moved-folder').textContent = t(folderMissing ? 'game.folderGone' : 'game.folderInUse', { path: movedFolder });
        $('use-install').hidden = !localFolder;
        $('use-install').textContent = localFolder ? t('game.useInstall', { path: localFolder }) : '';
        const busy = restartBlocked() || tile.verifying || tile.choosingInstall;
        for (const id of ['choose-install', 'keep-install', 'use-install']) $(id).disabled = !!busy;
    }

    async function selectInstall(action) {
        const tile = cur();
        const { movedFolder: folder, localFolder } = tile.game;
        if (!folder || tile.choosingInstall || tile.verifying) return;
        tile.choosingInstall = true;
        paintHome();
        try {
            const chosen = action === 'browse' ? await run('browse-folder') : action === 'local' ? localFolder : '';
            if (action !== 'keep' && !chosen) return;
            let result = await run('choose-install', { game: tile.desc.key, folder, chosen });
            if (result === 'verifying') {
                beginVerification(tile);
                paintHome();
                do {
                    await sleep(500);
                    const progress = await run(tile.desc.commands.verifyStatus);
                    if (!progress?.busy) result = progress?.message;
                } while (result === 'verifying');
            }
            if (result !== 'ok') return window.showToast(t(result === 'invalid' ? 'game.invalidInstall' : 'play.busy'), 'error');
            tile.chosenInstall = chosen;
            if (chosen) {
                tile.game = {}; // The previous Ready state is invalid even if a refresh fails.
                tile.updateStatus = '';
                await Promise.all([refreshParts(), window.GameChannelView?.followGame(tile.desc.key)]);
            }
            await gameState(tile);
        } finally {
            if (tile.verifying) {
                tile.verifying = false;
                tile.gameStatus = '';
                if (isCurrent(tile)) status('game-status', '');
            }
            tile.choosingInstall = false;
            paintHome();
        }
        if (isCurrent(tile) && state.page === 'game') $($('play').disabled ? 'setup-open' : 'play').focus();
    }

    function paintHome() {
        const tile = cur();
        if (!tile) return;
        const game = tile.game;
        const features = tile.desc.features;
        const preview = !!features.preview;
        if (state.page === 'gameSettings' && $('game-settings-graphics').hidden === hasGraphics(tile))
            refreshGameGraphics(tile).catch(console.error);
        const previewBusy = preview && (game.busy || tile.setupBusy || tile.verifying || tile.startingCards || tile.cards.busy);
        const ready = !!game.ready;
        const unsupported = windowsOnly(tile);
        const canPlay = !unsupported && (ready || !!game.runtimeFresh);
        const setUp = gameIsSetUp(tile);
        const missing = !!game.gameMissing;
        paintMovedInstall(tile);
        const phase = tile.play.phase || 'idle';
        const active = phase !== 'idle';
        const originals = originalsStatus(game);
        const originalsBlocked = !!originals;
        const pillTone = setUp && !originalsBlocked ? 'ok' : 'warn';
        $('match-data-open').hidden = !features.matchData || !state.settings.developerVersus;
        $('game-state').textContent = t(tile.choosingInstall && tile.verifying ? 'common.verifying' : active ? playPhaseKey(phase) : originals ||
            (ready ? 'game.ready' : setUp ? 'inPlace.gameSetUp' : missing ? 'inPlace.gameMissing' : 'game.notReady'));
        $('game-pill').hidden = unsupported;
        $('game-pill').className = 'pill ' + pillTone;
        $('game-state-dot').className = 'dot ' + pillTone;
        $('home-hero').classList.toggle('is-unset', !setUp);
        const shared = game.sharedInstallBlock;
        const played = tile.desc.playableVersion;
        const versionNote = game.updated && !features.versions && features.runtimeChannel && played && game.version && game.version !== played
            ? t('game.versionLineNotPlayed', { version: played, update: game.version }) : '';
        const sourceMessage = shared ? t('migration.block.' + shared) :
            missing ? t(game.sourcePath ? 'inPlace.missingPath' : 'inPlace.invalidRecord', { path: game.sourcePath }) :
            game.checkingRuntime ? t('play.runtimeChecking') :
            game.runtimeUnavailable ? t(state.settings.offline || state.settings.offlineSaved ?
                'gameChannel.homeOffline' : 'inPlace.runtimeUnavailable', { game: tile.desc.displayName }) :
            game.runtimeFresh ? t(game.runtimeFreshSource === 'channel' ? 'runtimeRepair.freshDownloaded' : 'runtimeRepair.fresh') :
            game.runtimeError ? t('runtimeRepair.problem', { detail: game.runtimeError }) :
            setUp && !ready ? t('inPlace.runtimeMissing') :
            [(game.firstStart || longFirstServerStart(tile)) && t('play.firstStart'), game.updated && !versionNote && t('play.baseOnly')].filter(Boolean).join(' ');
        status('game-source-notice', unsupported ? '' : [sourceMessage, versionNote].filter(Boolean).join(' '));
        const cardNotice = tile.desc.key === 'show26' && !unsupported && game.cardUseNotice;
        let cardNoticeText = '';
        if (cardNotice) {
            const reason = cardNotice.reason === 'unknown' ? cardNotice.first :
                t('cardUseNotice.' + cardNotice.reason, cardNotice);
            const advice = cardNotice.reason === 'unreadable' || cardNotice.reason === 'damaged' ? 'retry' : 'support';
            cardNoticeText = t('cardUseNotice.message', { reason }) + ' ' + t('cardUseNotice.' + advice);
        }
        if ($('show26-card-use-notice').textContent !== cardNoticeText)
            status('show26-card-use-notice', cardNoticeText);
        $('discord-presence-notice').hidden = !state.presenceNotice || tile.desc.key === 'show24intl';
        // Running as administrator and an unwritable data folder are start-up facts, shown on Home.
        $('administrator-notice').hidden = !state.settings.elevated || state.administratorNoticeDismissed;
        const dataWritable = state.settings.dataWritable;
        $('data-folder-notice').hidden = dataWritable !== false;
        if (dataWritable === false)
            $('data-folder-notice-text').textContent = t('notice.dataFolder', { folder: state.settings.dataFolder || '' });
        paintHomeRuntime(tile);
        const locked = state.startup.waiting || state.startup.deferred;
        const runtimeLocked = owner => phaseActive(owner) || owner.game.runtimeInUse || owner.repairing ||
            owner.cards.busy || owner.setupBusy || locked || !!owner.game.sharedInstallBlock || !!owner.gameUpdate;
        const repair = $('repair-runtime');
        repair.hidden = !game.runtimeRepairable || locked;
        repair.disabled = runtimeLocked(tile);
        $('update-runtime').hidden = !game.runtimeUpdateVersion || locked;
        $('update-runtime').disabled = repair.disabled || tile.startingPlay;
        for (const owner of tiles()) paintRuntimeActions(owner, locked, runtimeLocked(owner));
        status('runtime-repair-result', tile.results.repair);
        status('runtime-update-result', tile.results.update);
        const updateAction = $('launcher-update-action');
        if (window.LauncherUpdate.status?.state === 'ready') updateAction.disabled = restartBlocked();
        $('play').disabled = tile.choosingInstall || tile.startingOver || previewBusy || !canPlay || locked || active || tile.startingPlay ||
            (game.runtimeInUse && !game.cardImporting) || tile.repairing || !!shared || !!originalsBlocked || !!tile.originalsAction;
        $('play').hidden = active;
        $('show26-play-offline').hidden = !preview || !setUp || active;
        $('show26-play-offline').disabled = $('play').disabled;
        const previewCards = preview && setUp;
        const supportsCards = cardsSupported(tile);
        // Show 21's and 22's offline versions have no cards at all, so they say nothing about them.
        const noCards = cardsComeWithServer(tile) && !supportsCards;
        $('cards-panel').hidden = noCards || (!features.cardImport && !features.unlockAllCards && !previewCards);
        const unavailable = $('cards-unavailable');
        unavailable.hidden = noCards || !(features.cardImport || features.unlockAllCards) || supportsCards;
        const unavailableKey = tile.desc.key === 'show20' ? 'cards.unsupportedShow20' : 'cards.unsupported';
        unavailable.setAttribute('data-i18n', unavailableKey);
        unavailable.textContent = t(unavailableKey);
        $('cards-download').hidden = !features.cardImport || !supportsCards;
        $('unlock-all-cards-row').hidden = !features.unlockAllCards || !supportsCards;
        $('unlock-all-cards').checked = tile.unlockAllCards === true;
        $('unlock-all-cards').disabled = !supportsCards || tile.savingUnlockAllCards ||
            tile.unlockAllCardsAvailable !== true || active || tile.startingPlay || !!game.runtimeInUse ||
            !!tile.cards.busy || tile.startingCards || tile.repairing;
        status('unlock-all-cards-status', supportsCards && tile.unlockSaveFailed ? t('settings.saveError') : '');
        paintOnline(tile, active);
        $('show26-cards-panel').hidden = !previewCards;
        const cardsBusy = !ready || active || !!previewBusy || locked || !!tile.gameUpdate;
        $('show26-verify-cards').disabled = cardsBusy;
        $('show26-card-repair').disabled = cardsBusy;
        $('show26-fetch-cards').disabled = cardsBusy || !!state.settings.offline || !!state.settings.offlineSaved;
        if (tile.mods) $('mods').setAttribute('title', t('game.modsOn', tile.mods));
        else $('mods').removeAttribute('title');
        $('mods').hidden = !(features.mods || features.rosterSaves);
        if (previewCards) paintPreviewCards(tile);
        $('stop-play').hidden = !active;
        // A server with a stop file may take up to 75 s to save a match result: say so after a second.
        const saving = phase === 'saving';
        $('stop-play').disabled = phase === 'stopping' || saving;
        $('stop-play').textContent = t(saving ? 'play.saving' : 'play.stop');
        status('play-saving', saving ? [t('play.savingHelp'), state.closePending && t('play.closingAfterSave')]
            .filter(Boolean).join(' ') : '');
        paintShow24Match(tile);
        $('verify').disabled = tile.choosingInstall || windowsOnly(tile) || !!locked || !!previewBusy || active || !!game.checkingRuntime || !!tile.cards.busy || tile.verifying ||
            !!tile.gameUpdate;
        $('remove-game-copy').hidden = !features.removeCopy || !game.installedCopy || active || !!tile.cards.busy;
        $('play').classList.toggle('btn-primary', canPlay);
        $('play').classList.toggle('btn-secondary', !canPlay);
        if (canPlay && !active && !originalsBlocked) $('play').setAttribute('data-autofocus', '');
        else $('play').removeAttribute('data-autofocus');
        const setupUnavailable = active || !!tile.cards.busy || !!game.checkingRuntime;
        $('setup-open').hidden = setupUnavailable || setUp;
        $('setup-open').querySelector('span').textContent = t(missing && tile.chosenInstall && tile.chosenInstall === game.folder ?
            'inPlace.setUpAgain' : 'game.setup');
        $('game-settings-open').hidden = false;
        $('setup-open').disabled = $('setup-again').disabled = unsupported || !!previewBusy || !!locked;
        $('setup-again').hidden = setupUnavailable || !setUp;
        const more = $('game-more');
        paintStartOver(tile);
        paintProgressOffer(tile);
        more.parentElement.hidden = $('setup-again').hidden && $('remove-game-copy').hidden && $('start-over').hidden;
        if (more.parentElement.hidden) setGameMore(false);
        $('home-before').hidden = preview || setUp || missing;
        const baseOnly = tile.desc.updateVersion === '';
        paintOfflineNote(tile);
        $('home-update').hidden = baseOnly;
        $('home-install-step').textContent = baseOnly ? '2' : '3';
        $('home-update-label').textContent = baseOnly ? '' : t('game.beforeUpdate', { version: tile.desc.updateVersion });

        if (features.cardImport && supportsCards) paintCards();
        paintGameList();
        paintUpdateBadge();
        paintHomeVersions();
        paintOriginals(tile);
        const meta = $('game-meta');
        meta.textContent = unsupported ? t('show26.windowsOnly') : '';
        if (unsupported) return;
        const folder = state.settings.portable && !game.movedFolder && !preview && tile.desc.key !== 'show15'
            ? game.externalFolder : '';
        const path = folder ? t('game.externalFolder', { folder }) : game.folder || game.runtimePath;
        if (!setUp && !(preview && path)) {
            if (folder) meta.textContent = path;
            else if (!missing) meta.textContent = t(preview ? 'show26.intro' : 'game.intro');
            return;
        }
        const fields = [make('span', '', t('game.versionLine', { version: gameVersion(tile) || t('game.unknown') }))];
        if (path) fields.push(make('span', 'mono', path));
        if (tile.desc.key === 'show24intl' && game.baseFolder)
            fields.push(make('span', 'mono', t('originals.base', { path: game.baseFolder })));
        fields.forEach((field, index) => {
            if (index) {
                const separator = make('i', 'sep');
                separator.setAttribute('aria-hidden', 'true');
                meta.appendChild(separator);
            }
            meta.appendChild(field);
        });
    }

    const originalsGroups = ['rosters', 'logos', 'uniforms', 'menus'];
    let originalsListKey;

    function originalsDescription(file) {
        const found = file.found || t('originals.' + file.state);
        const extra = file.sourceState ? ' · ' + t('originals.source', { state: t('originals.' + file.sourceState) }) : '';
        return file.where + '\n' + found + extra;
    }

    function paintOriginals(tile) {
        const isEdition = tile.desc.key === 'show24intl';
        const data = isEdition && tile.game.originals;
        const duringPlay = isEdition && tile.play.phase === 'editionOriginals';
        const busy = data?.busy || duringPlay;
        const files = data?.files || [];
        const menu = isEdition && editionMenuFile(editionRefusalLine(tile));
        const panel = $('originals-panel');
        $('originals-mods-note').hidden = !isEdition;
        panel.hidden = !(busy || menu || (data && data.state !== 'complete'));
        if (panel.hidden) return;
        const meter = $('originals-progress');
        meter.hidden = !busy;
        if (busy && data?.bytesTotal) {
            meter.max = data.bytesTotal;
            meter.value = data.bytesDone;
        } else meter.removeAttribute('value');
        const message = busy ? (data?.filesTotal ? t('originals.progress', { done: data.filesDone, total: data.filesTotal }) :
            t('originals.checking')) : files.length ? t(files.length === 1 ? 'originals.missingOne' : 'originals.missingCount',
            { count: files.length }) :
            menu ? t('originals.menu', { file: menu }) : t('originals.' + data.state);
        if ($('originals-status').textContent !== message) $('originals-status').textContent = message;
        $('originals-base').textContent = t('originals.base', { path: tile.game.baseFolder || '—' });
        const cancel = $('originals-cancel');
        cancel.hidden = !data?.cancelable;
        for (const id of ['originals-recheck', 'originals-folder', 'originals-copy'])
            $(id).disabled = !!(busy || tile.originalsAction || phaseActive(tile) || tile.game.runtimeInUse);
        $('originals-copy').hidden = !files.length;
        const list = $('originals-list');
        list.hidden = !files.length;
        const groups = originalsGroups.map(key => [t('originals.' + key),
            files.filter(file => file.group === key).map(originalsDescription)]);
        const key = JSON.stringify(groups);
        if (key === originalsListKey) return;
        originalsListKey = key;
        list.textContent = '';
        list.scrollTop = 0;
        for (const [label, descriptions] of groups) {
            if (!descriptions.length) continue;
            list.appendChild(make('h3', 'section-h', label));
            const contents = make('ul');
            for (const description of descriptions) contents.appendChild(make('li', '', description));
            list.appendChild(contents);
        }
    }

    async function checkOriginals(pick) {
        const tile = cur();
        const button = $(pick ? 'originals-folder' : 'originals-recheck');
        if (tile.desc.key !== 'show24intl' || tile.originalsAction || button.disabled) return;
        tile.originalsAction = true;
        paintHome();
        try {
            const source = pick ? await run('browse-folder') : '';
            if ((pick && !source) || !isCurrent(tile) || state.page !== 'game') return;
            if (await run('check-show24intl-originals', { source }) !== true) {
                window.showToast(t('play.busy'), 'error');
                return;
            }
            await gameState(tile);
            if (tile.game.originals?.state === 'complete' && editionMenuFile(editionRefusalLine(tile))) {
                tile.play = {};
                if (isCurrent(tile)) renderPlayResult();
            }
        } finally {
            tile.originalsAction = false;
            if (isCurrent(tile) && state.page === 'game') {
                paintHome();
                ($('originals-panel').hidden ? $('play') : button).focus();
            }
        }
    }

    // Show 23 and Show 24 "Play online": offered only when the game's engine and server set supports online
    // play (pvp-online-v1); hidden otherwise. The switch applies at the next Play.
    function paintOnline(tile, active) {
        const online = tile.game.online;
        const panel = $('online-panel');
        panel.hidden = !online?.offered;
        if (panel.hidden) return;
        const show23 = tile.desc.key === 'show23';
        const help = $('online-help');
        help.dataset.i18n = show23 ? 'online.help23' : 'online.help';
        help.textContent = t(help.dataset.i18n);
        $('online-more-details').hidden = show23;
        const toggle = $('online-play');
        if (!tile.savingOnline) toggle.checked = show23 ? online.enabled !== false : online.enabled === true;
        toggle.disabled = active || !!tile.startingPlay || !!tile.savingOnline;
        const name = state.settings.playerName;
        status('online-status', tile.onlineSaveFailed ? t('settings.saveError') :
            !online.connected ? t('online.needsOnline') :
            active ? t('online.nextPlay') :
            !show23 && online.enabled && !name ? t('online.needsName') : '');
        const input = $('online-name');
        if (document.activeElement !== input) input.value = name || '';
    }

    function paintRuntimeActions(owner, locked, busy) {
        const id = name => runtimeActionId(owner.desc, name);
        const update = $(id('settings-update-runtime'));
        const rollback = $(id('settings-rollback-runtime'));
        if (!update || !rollback) return;
        update.hidden = !owner.game.runtimeUpdateVersion || locked;
        const previous = owner.game.runtimeRollbackVersion;
        rollback.hidden = !previous || locked;
        rollback.textContent = previous ? t('runtimeChange.rollback') + ' (' + previous + ')' : '';
        update.disabled = rollback.disabled = !!busy || owner.startingPlay;
        $(id('runtime-action-buttons')).hidden = update.hidden;
        const blocked = owner.game.runtimeRollbackBlocked;
        status(id('settings-runtime-note'), blocked ? t('runtimeChange.blockedShort') : '');
        $(id('settings-runtime-note')).title = blocked ? t('runtimeChange.blocked') : '';
        status(id('settings-runtime-result'), owner.results.update);
    }

    function homeRuntimeOffer(info) {
        return !!info.latest && (info.phase === 'available' || info.phase === 'up-to-date' ||
            (info.phase === 'error' && !!info.downloadAssets?.length));
    }

    function paintHomeRuntime(tile) {
        if (!tile) return;
        const view = window.GameChannelView;
        const game = tile.game;
        const info = view?.info(tile.desc.key);
        if (game.ready) tile.homeInstall = false;
        const shown = !tile.desc.features.preview && (game.runtimeUnavailable || (tile.homeInstall && game.setUp));
        const offline = state.settings.offline || state.settings.offlineSaved;
        const section = $('home-runtime-download');
        section.hidden = !shown;
        if (section.hidden) return;
        const action = $('home-runtime-action');
        if (offline) {
            action.hidden = true;
            $('home-runtime-cancel').hidden = true;
            $('home-runtime-progress-row').hidden = true;
            status('home-runtime-status', '');
            return;
        }
        const locked = state.startup.waiting || state.startup.deferred || !!game.sharedInstallBlock;
        const attempt = info && JSON.stringify([game.folder, info.channel]);
        if (state.page === 'game' && !locked && attempt && tile.homeChecked !== attempt && !tile.homeRuntimeWork &&
            (!info.phase || info.phase === 'idle')) {
            tile.homeChecked = attempt;
            void homeRuntimeAction(tile, false);
        }
        const phase = info?.phase;
        const downloading = phase === 'downloading';
        const retry = phase === 'error' || phase === 'unpublished';
        action.textContent = retry ? t('gameChannel.homeRetry') : info && homeRuntimeOffer(info) ?
            t(info.missing > 0 ? 'gameChannel.homeOffer' : 'gameChannel.homeCached',
                { version: info.latest, size: view.size(info.missing) }) : t('gameChannel.homeDownload');
        action.hidden = downloading || phase === 'installing';
        action.disabled = !view || !!locked || !!game.checkingRuntime || !!tile.homeRuntimeWork || !!info?.busy || !!info?.blocked;
        const cancel = $('home-runtime-cancel');
        if (!downloading) tile.homeCanceling = false;
        cancel.hidden = !downloading;
        cancel.disabled = !!tile.homeCanceling;
        $('home-runtime-progress-row').hidden = !downloading;
        const bar = $('home-runtime-progress');
        if (downloading && info.total > 0) {
            bar.setAttribute('max', String(info.total));
            bar.setAttribute('value', String(info.done || 0));
        } else bar.removeAttribute('value');
        const message = tile.homeCanceling && downloading ? t('cards.canceling') :
            info?.canceled ? t('gameChannel.homeCanceled') : phase && phase !== 'idle' ? view.line(info) :
            tile.homeRuntimeWork ? t('gameChannel.checking') : '';
        $('home-runtime-progress-label').textContent = downloading ? message : '';
        status('home-runtime-status', downloading ? '' : message);
    }

    async function homeRuntimeAction(tile, userRequested) {
        if (tile.homeRuntimeWork) return;
        const view = window.GameChannelView;
        const key = tile.desc.key;
        const info = view.info(key) || {};
        tile.homeRuntimeWork = true;
        try {
            let offered = info;
            if (!homeRuntimeOffer(offered)) {
                await view.checkGame(key);
                offered = view.info(key) || {};
                if (['error', 'unpublished'].includes(info.phase)) return;
            }
            if (userRequested && homeRuntimeOffer(offered)) {
                tile.homeInstall = true;
                if (await view.fetchSet(key, undefined, offered.latest, true)) await gameState(tile);
            }
        } catch (error) {
            console.error(error);
            window.showToast(t('support.error'), 'error');
        } finally {
            tile.homeRuntimeWork = false;
            if (isCurrent(tile)) paintHomeRuntime(tile);
        }
    }

    function restartBlocked() {
        return tiles().some(tile => !!(tile.game.runtimeInUse || tile.startingPlay || phaseActive(tile) ||
            tile.choosingInstall || tile.cards.busy || tile.setupBusy || tile.repairing || tile.followingRuntime || tile.gameUpdate || tile.startingOver ||
            (tile.desc.features.preview && (tile.verifying || tile.startingCards || tile.game.busy))));
    }

    function watchRepairAvailability(tile) {
        const available = () => tile.game.runtimeRepairable || tile.game.runtimeUpdateVersion || tile.game.runtimeRollbackVersion;
        if (tile.watchingRepair || !available()) return;
        tile.watchingRepair = true;
        void (async () => {
            try {
                while (available()) {
                    await sleep(1000);
                    if (tile.repairing || tile.setupBusy || tile.gameUpdate || tile.followingRuntime) continue;
                    const latest = await run(tile.desc.commands.status);
                    if (!latest) break;
                    tile.game = latest;
                    paintHome();
                }
            } finally {
                tile.watchingRepair = false;
            }
        })().catch(console.error);
    }

    async function changeRuntime(tile, button, operation = 'repair') {
        if (!tile || $(button).disabled || $(button).hidden) return;
        const repair = operation === 'repair';
        const version = operation === 'update' ? tile.game.runtimeUpdateVersion : tile.game.runtimeRollbackVersion;
        const key = repair ? 'runtimeRepair.button' : 'runtimeChange.' + operation;
        const prompt = repair ? 'runtimeRepair.confirm' : 'runtimeChange.confirm.' + operation;
        const confirm = await window.showMessageBox(t(key), t(prompt, { version }),
            [{ label: t('common.cancel'), cancel: true }, t(key)]);
        if (confirm !== 1 || tile.repairing || $(button).disabled || $(button).hidden) return;
        const commands = tile.desc.commands;
        const output = (text) => {
            tile.results[repair ? 'repair' : 'update'] = text;
            paintHome();
        };
        tile.repairing = true;
        paintHome();
        output(t(repair ? 'runtimeRepair.working' : 'runtimeChange.working'));
        try {
            if (!await (repair ? run(commands.repair) : run(commands.changeRuntime, { operation, version }))) {
                output(t('runtimeRepair.inUse'));
                return;
            }
            let result;
            do {
                result = await run(commands.runtimeStatus);
                if (!result?.busy) break;
                await sleep(250);
            } while (true);
            output(result?.success ? t(repair ? 'runtimeRepair.repaired' : 'runtimeChange.done.' + operation, { version }) :
                result?.error === 'in-use' ? t('runtimeRepair.inUse') :
                    t(repair ? 'runtimeRepair.failed' : 'runtimeChange.failed', { detail: result?.error || '' }));
        } finally {
            tile.repairing = false;
            await gameState(tile);
            await refreshParts();
            // The game's engine and server row names the installed release too.
            await window.GameChannelView?.refresh();
        }
    }

    // The Show 26 Mods page exists only for a package whose capability list has mod-overlay-v1; a
    // missing key or list keeps it hidden. get-show26 answers once the launcher has probed the
    // package, so ask again until it does.
    function applyShow26Mods(tile) {
        if (!tile.game.setUp) {
            tile.desc.features.mods = false;
            if (isCurrent(tile)) $('mods').hidden = !tile.desc.features.rosterSaves;
            return;
        }
        if (tile.game.modsKnown === false) watchShow26Mods(tile);
        const mods = tile.game.modsKnown !== false && tile.game.mods === true;
        tile.desc.features.mods = mods;
        if (isCurrent(tile)) $('mods').hidden = !(mods || tile.desc.features.rosterSaves);
    }

    function watchShow26Mods(tile) {
        if (tile.watchingMods || !tile.desc.features.preview) return;
        tile.watchingMods = true;
        void (async () => {
            try {
                for (let attempt = 0; attempt < 40 && !tile.game.modsKnown; attempt++) {
                    await sleep(250);
                    const status = await run(tile.desc.commands.status);
                    if (!status) return;
                    tile.game = status;
                    if (status.modsKnown) {
                        applyShow26Mods(tile);
                        if ((status.cardChecks || status.startOver) && isCurrent(tile)) paintHome();
                        return;
                    }
                }
            } finally {
                tile.watchingMods = false;
            }
        })().catch(console.error);
    }

    async function gameState(tile = cur()) {
        tile.game = await run(tile.desc.commands.status) || {};
        tile.mods = null;
        if (tile.desc.features.preview) applyShow26Mods(tile);
        paintHome();
        findProgress(tile).catch(console.error);
        const checking = () => tile.game.checkingRuntime || (tile.game.originals?.busy && !phaseActive(tile));
        if (checking() && !tile.followingRuntime) {
            tile.followingRuntime = true;
            try {
                do {
                    await sleep(250);
                    tile.game = await run(tile.desc.commands.status) || {};
                    paintHome();
                } while (checking());
                if (tile.game.ready && tile.desc.features.versions) await refreshParts();
            } finally {
                tile.followingRuntime = false;
                paintHome();
            }
        }
        watchRepairAvailability(tile);
        if (tile.desc.features.unlockAllCards && !tile.savingUnlockAllCards) await refreshUnlock(tile);
        await refreshCards(tile);
        if (tile.game.ready && tile.desc.features.mods) {
            const folder = tile.game.folder;
            const result = await run('get-mods', { game: tile.desc.key });
            if (tile.game.folder === folder && result?.installed) {
                const mods = result.mods || [];
                tile.mods = { enabled: mods.filter(mod => mod.enabled && !mod.error).length, total: mods.length };
                paintHome();
            }
        }
    }

    async function refreshUnlock(tile) {
        const settings = await run('get-settings', { game: tile.desc.key });
        tile.unlockAllCards = settings?.unlockAllCards;
        tile.unlockAllCardsAvailable = settings?.unlockAllCardsAvailable;
        paintHome();
    }

    function cardImportDate(card, locale) {
        if (!card?.date || !Number.isSafeInteger(card.cards)) return '';
        // Display the local day for a known finish time, or the cache's UTC day.
        const finished = typeof card.finished === 'string' &&
            new Date(card.finished.replace(/(\.\d{3})\d+/, '$1'));
        const local = finished && Number.isFinite(+finished);
        const date = local ? finished : new Date(card.date + 'T00:00:00Z');
        return Number.isFinite(+date) ? new Intl.DateTimeFormat(locale === 'en' ? 'en-GB' : locale,
            { day: 'numeric', month: 'short', year: 'numeric', ...(local ? {} : { timeZone: 'UTC' }) }).format(date) : '';
    }

    function paintCards() {
        const tile = cur();
        const card = tile.cards;
        const blocked = state.settings.offline || state.settings.offlineSaved ? 'offline' :
            tile.startingPlay || phaseActive(tile) ? 'playing' :
            tile.setupBusy || tile.verifying || tile.repairing || tile.gameUpdate ? 'busy' :
            card.blocked || (!tile.game.ready ? 'setup' : '');
        const locale = window.LauncherI18n.getLanguage();
        const date = cardImportDate(card, locale);
        status('cards-status', date ? t('cards.imported', {
            count: new Intl.NumberFormat(locale).format(card.cards),
            date
        }) : t('cards.none'));
        const button = $('import-cards');
        button.disabled = !!(blocked || card.busy || card.paused || card.resuming || tile.startingCards);
        // The cards count without their pictures. This also holds after a restart, when there is no result.
        const missing = !card.busy && !card.paused && Number.isSafeInteger(card.missingPictures) ? card.missingPictures : 0;
        const start = missing ? 'cards.startPictures' : 'cards.start';
        button.setAttribute('data-i18n', start);
        button.textContent = t(start);
        status('cards-blocked', card.paused ? t('cards.paused') : blocked && !card.busy ? t('cards.' + blocked) : '');
        $('cancel-card-import').hidden = !(card.busy || card.wanted);
        $('cancel-card-import').disabled = !!card.canceling;
        paintCardProgress(tile);
        const note = tile.desc.key === show23Game.key ? cardsNote(card) :
            tile.desc.key === 'show20' ? 'cards.catalogueNote' :
            cardListOnly(tile) ? 'cards.noteListOnly' : 'cards.downloadNote';
        $('cards-note').setAttribute('data-i18n', note);
        $('cards-note').textContent = t(note);
        const ended = card.result || (missing ? 'picturesMissing' : '');
        const result = (cardsWithoutPictures(tile) && ['network', 'canceled'].includes(ended)) ||
            (tile.desc.key === 'show20' && ended === 'serverRunning') ? ended + 'Show20' : ended;
        const values = { path: card.log || '', count: new Intl.NumberFormat(locale).format(missing) };
        let message = result && result !== 'complete' ? t('cards.' + result, values) : '';
        if (card.ratings && card.result) {
            const step = t(card.step === 'ratings' ? 'cards.ratings' : 'cards.title');
            const detail = { failed: 'downloadFailed', launch: 'downloadLaunch', canceledShow20: 'downloadCanceled',
                complete: 'downloadComplete' }[result] || result;
            message = t('cards.stepResult', { step, result: t('cards.' + detail, values) });
        }
        if (result === 'networkShow20') message += ' ' + t('cards.resumes');
        status('cards-result', message);
    }

    function paintCardProgress(tile, prefix = '') {
        const card = tile.cards;
        const fallback = Number.isSafeInteger(card.elapsedSeconds);
        const pictureOnly = Number.isSafeInteger(card.pictureTotal) && !card.total;
        const showList = prefix && tile.game.cardChecks && card.total > 0;
        $(prefix + 'cards-progress-row').hidden = !(card.busy || (!prefix && tile.startingCards)) ||
            (!showList && (fallback || pictureOnly));
        const progress = $(prefix + 'cards-progress');
        if (card.busy && card.total) {
            progress.setAttribute('max', String(card.total));
            progress.setAttribute('value', String(card.page));
        } else progress.removeAttribute('value');
        const number = new Intl.NumberFormat(window.LauncherI18n.getLanguage());
        const text = showList ? t('show26Cards.pages', {page: number.format(card.page), total: number.format(card.total)}) :
            t(card.canceling ? 'cards.canceling' : card.step === 'ratings' && !card.total ?
                'cards.cardsFinished' : card.total ? 'cards.progress' : 'cards.preparing', card);
        const left = card.step === 'ratings' || (prefix && tile.game.cardChecks) ? '' : pageTimeLeft(tile, card, 'pageRate');
        status(prefix + 'cards-progress-text', left ? text + ' · ' + left : text);
        paintCardPictures(tile, window.LauncherI18n.getLanguage(), prefix);
        if (!prefix) paintCardRatings(tile);
    }

    function paintCardRatings(tile) {
        const card = tile.cards;
        const shown = card.ratings && card.busy;
        $('cards-ratings-row').hidden = !shown;
        const bar = $('cards-ratings');
        if (!shown || !card.ratingsTotal) bar.removeAttribute('value');
        else {
            bar.setAttribute('max', String(card.ratingsTotal));
            bar.setAttribute('value', String(card.ratingsPage));
        }
        const progress = { busy: shown && card.step === 'ratings', page: card.ratingsPage, total: card.ratingsTotal,
            etaSeconds: card.ratingsEtaSeconds, reusedPages: card.ratingsReusedPages, canceling: card.canceling };
        const left = pageTimeLeft(tile, progress, 'ratingsRate');
        const text = t(progress.busy ? progress.total ? 'cards.ratingsProgress' : 'cards.ratingsPreparing' :
            'cards.ratingsWaiting', progress);
        status('cards-ratings-text', shown ? [text, left].filter(Boolean).join(' · ') : '');
    }

    function paintPreviewCards(tile) {
        const card = tile.cards;
        const content = tile.game.cardContent;
        if (tile.game.cardChecks && card.operation && card.operation !== 'download') {
            $('show26-cards-progress-row').hidden = true;
            $('show26-cards-pictures-row').hidden = true;
        } else paintCardProgress(tile, 'show26-');
        const action = tile.game.cardChecks && (previewCardMode(content) === 'update' || previewCardsNeedUpdate(card)) ?
            'show26Cards.update' : 'cards.start';
        $('show26-fetch-cards').setAttribute('data-i18n', action);
        $('show26-fetch-cards').textContent = t(action);
        if (tile.game.cardChecks) {
            paintShow26CardCheck(tile);
            return;
        }
        for (const id of ['show26-verify-cards', 'show26-card-details', 'show26-card-repair',
            'show26-card-log', 'show26-card-items', 'show26-card-offline']) $(id).hidden = true;
        const locale = window.LauncherI18n.getLanguage();
        const number = new Intl.NumberFormat(locale);
        const pictures = content?.pictures || 0;
        const imported = content?.import;
        const date = cardImportDate(imported, locale);
        let installed = content?.catalogue && pictures > 0 ?
            t(pictures === 1 ? 'show26.cardsReadyOne' : 'show26.cardsReadyCount', { count: number.format(pictures) }) :
            content?.catalogue || pictures > 0 ? t('show26.cardsPartial') : '';
        if (date) {
            if (imported.changed === false) installed = t('cards.checked', { date });
            else {
                installed = t('cards.imported', { count: number.format(imported.cards), date });
                if (pictures > 0) installed += ' ' + t(pictures === 1 ? 'cards.importedPicture' : 'cards.importedPictures',
                    { count: number.format(pictures) });
            }
        }
        status('show26-cards-status', card.busy || tile.startingCards ? '' : installed);
        const showElapsed = card.busy && Number.isSafeInteger(card.elapsedSeconds);
        let fallback = '';
        if (showElapsed) {
            const seconds = new Intl.NumberFormat(locale, { minimumIntegerDigits: 2 }).format(card.elapsedSeconds % 60);
            const minutes = number.format(Math.floor(card.elapsedSeconds / 60));
            const elapsed = t('show26.cardsElapsed', { time: minutes + ':' + seconds });
            fallback = (Number.isSafeInteger(card.picturesSaved) ?
                t('show26.cardsSaved', { count: number.format(card.picturesSaved) }) : t('show26.cardsWorking')) +
                ' · ' + elapsed;
        }
        status('show26-cards-fallback', showElapsed && card.canceling ? t('cards.canceling') : fallback);
        $('show26-cancel-cards').hidden = !card.busy;
        $('show26-cancel-cards').disabled = !!card.canceling;
        const result = card.result === 'failed' ? t('show26.cardsFailed') :
            card.result === 'canceled' ? t('show26.cardsCanceled') : '';
        status('show26-cards-result', [result, window.LauncherI18n.show26SetupError(card) || card.message, card.log].filter(Boolean).join(' '));
    }

    function previewCardMode(content) {
        if (content?.state === 'incomplete') return 'incomplete';
        return content?.state === 'complete' || content?.catalogue || content?.pictures > 0 ? 'update' : 'first';
    }

    function previewCardsNeedUpdate(card) {
        const result = card.check;
        return !!(result?.pictures && !card.busy && (result.list !== 'ok' || result.pictures.missing ||
            result.pictures.damaged || (!card.canRepair && ['missing', 'damaged'].includes(result.prepared))));
    }

    // Newer Show 26 packages end a failed card list with a plain sentence for the player. Older ones print
    // technical text ("invalid catalogue page 3"), which stays in the log.
    function cardListReason(message) {
        const text = /^Prepare failed: (.+)$/.exec(message || '')?.[1].trim() || '';
        return text.length <= 400 && /^[A-Z][^\\<>{}]*\.$/.test(text) && !/:\/\//.test(text) ? text : '';
    }

    function cardQuantity(key, count, locale, number) {
        const category = new Intl.PluralRules(locale).select(count);
        const form = locale === 'ru' && category === 'few' ? 'Few' : count > 0 && category === 'one' ? 'One' : 'Other';
        return t('show26Cards.' + key + form, {count: number.format(count)});
    }

    function paintShow26CardCheck(tile) {
        const card = tile.cards;
        const content = tile.game.cardContent;
        const mode = previewCardMode(content);
        const locale = window.LauncherI18n.getLanguage();
        const number = new Intl.NumberFormat(locale);
        const busy = card.busy || tile.startingCards;
        const checking = card.operation === 'verify' || card.operation === 'repair';
        const result = !busy && checking ? card.check : null;
        const offline = state.settings.offline || state.settings.offlineSaved;
        const issues = result && (result.pictures.missing || result.pictures.damaged);
        const gameCopies = result?.prepared === 'missing' || result?.prepared === 'damaged';
        const details = !!(result?.items.length || result?.items_truncated);
        $('show26-verify-cards').hidden = mode === 'first';
        $('show26-cancel-cards').hidden = !card.busy;
        $('show26-cancel-cards').disabled = !!card.canceling;
        $('show26-card-details').hidden = !details;
        $('show26-card-repair').hidden = !result || !card.canRepair;
        const downloadFailed = card.operation === 'download' && card.code !== 'listFailed';
        $('show26-card-log').hidden = busy || !(checking || downloadFailed) || card.result !== 'failed' || !card.log;
        status('show26-card-offline', offline && !busy ? t('cards.offline') : '');
        const imported = content?.import;
        const date = cardImportDate(imported, locale);
        const importLine = date && (mode !== 'incomplete' || typeof imported.changed === 'boolean') ?
            t(imported.changed === false ? 'cards.checked' : 'cards.imported', {count: number.format(imported.cards), date}) : '';
        status('show26-cards-status', busy ? '' : [
            mode === 'incomplete' ? t('show26Cards.kept') : '', importLine ||
                (mode === 'update' && !result ? t('show26Cards.available') : '')
        ].filter(Boolean).join(' '));
        const counts = /^(\d+)\/(\d+)$/.exec(card.progress || '');
        let progress = '';
        if (card.busy) {
            if (card.canceling) progress = t('cards.canceling');
            else if (card.operation === 'check') progress = t('show26Cards.looking');
            else if (checking) progress = counts ? t('show26Cards.checkPictures',
                {done: number.format(+counts[1]), total: number.format(+counts[2])}) :
                t(card.verifying || card.operation === 'verify' ? 'show26Cards.checking' : 'show26Cards.repairing');
            else if (Number.isSafeInteger(card.elapsedSeconds)) progress = t('show26.cardsWorking');
        }
        status('show26-cards-fallback', progress);
        let message = '';
        if (card.result === 'canceled') message = t(checking || card.operation === 'check' ?
            'show26Cards.canceled' : 'show26.cardsCanceled');
        else if (!busy && card.result === 'failed') {
            const held = window.LauncherI18n.show26SetupError(card);
            if (held) message = held;
            else if (checking) message = t('show26Cards.didNotFinish');
            else if (card.code === 'listFailed' || card.operation === 'check') {
                const reason = cardListReason(card.message);
                message = reason ? [t(card.operation === 'check' ? 'show26Cards.didNotFinish' : 'show26.cardsFailed'), reason].join(' ') :
                    t(card.hadCards ? 'show26Cards.siteFailed' : 'show26Cards.siteFailedEmpty');
            }
            else message = [t('show26.cardsFailed'), card.message].filter(Boolean).join(' ');
        } else if (result) {
            if (result.list !== 'ok') message = t('show26Cards.badList');
            else if (issues) message = [
                result.pictures.missing && cardQuantity('missing', result.pictures.missing, locale, number),
                result.pictures.damaged && cardQuantity('damaged', result.pictures.damaged, locale, number),
                t('show26Cards.onlyNeeded')
            ].filter(Boolean).join(' ');
            else if (card.canRepair) message = t('show26Cards.textures');
            else if (gameCopies) message = t('show26Cards.badTextures');
            else {
                const date = cardImportDate({cards: result.cards, date: result.list_date?.slice(0, 10),
                    finished: result.list_date}, locale);
                const cards = cardQuantity('cards', result.cards, locale, number);
                const pictures = cardQuantity('pictures', result.pictures.needed, locale, number);
                message = t('show26Cards.complete', {cards, pictures}) +
                    (date ? ' ' + t('show26Cards.listDate', {date}) : '');
            }
        }
        const verify = $('show26-verify-cards');
        const label = !busy && checking && card.result === 'failed' ? 'show26Cards.tryAgain' : 'show26Cards.verify';
        verify.setAttribute('data-i18n', label);
        verify.textContent = t(label);
        const list = $('show26-card-items');
        list.hidden = !details || !tile.cardDetails;
        $('show26-card-details').setAttribute('aria-expanded', String(!list.hidden));
        if (!list.hidden) {
            list.textContent = '';
            for (const row of result.items) list.appendChild(make('li', '', t('show26Cards.' + row.state + 'Item', {card: row.card})));
            if (result.items_truncated) list.appendChild(make('li', '', t('show26Cards.more')));
        }
        const announcement = $('show26-cards-result');
        announcement.hidden = false;
        if (announcement.textContent !== message) announcement.textContent = message;
    }

    // What the first import costs: without the 1.21 update most card pictures are not in the game files.
    function cardsNote(card) {
        return card.gameUpdate === true ? 'cards.note' : card.gameUpdate === false ? 'cards.noteBase' : 'cards.noteUnknown';
    }

    function cardDownloadNotice(tile) {
        const game = tile.desc.key;
        if (game === 'show26' && tile.game.cardChecks) {
            const count = new Intl.NumberFormat(window.LauncherI18n.getLanguage()).format(3000);
            return t('show26Cards.first', {count}) + ' ' + t('cards.canCancel');
        }
        const duration = game === show23Game.key ? cardsNote(tile.cards) :
            game === 'show20' ? (tile.cards.ratings ? 'cards.firstShow20Ratings' : 'cards.firstShow20') :
            cardListOnly(tile) ? 'cards.noteListOnly' : 'cards.firstLong';
        return [t(duration), t('cards.canCancel'), ...(game === 'show26' ? [] : [t('cards.resumes')])].join(' ');
    }

    async function confirmCardDownload(tile, title = 'cards.start') {
        if (tile.confirmingCards) return false;
        tile.confirmingCards = true;
        try {
            return await window.showMessageBox(t(title), cardDownloadNotice(tile),
                [{ label: t('launcherUpdate.notNow'), cancel: true }, t('launcherUpdate.download')]) === 1;
        } finally {
            tile.confirmingCards = false;
        }
    }

    function completedCardImport(tile) {
        if (tile.desc.features.preview) {
            const content = tile.game.cardContent;
            return content?.catalogue && content.pictures > 0;
        }
        return !!tile.cards.date && Number.isSafeInteger(tile.cards.cards) &&
            (!tile.cards.ratings || tile.cards.ratingsReady === true);
    }

    // Skip known cached pages and sample page transitions that take real time.
    function pageTimeLeft(tile, card, rateKey) {
        if (!card.busy || !card.total || card.page >= card.total || card.counted || card.canceling) {
            tile[rateKey] = null;
            return '';
        }
        if (card.page <= (card.reusedPages ?? 0)) {
            tile[rateKey] = null;
            return t('cards.estimating');
        }
        const now = Date.now();
        const previous = tile[rateKey];
        if (!previous || previous.total !== card.total || previous.page !== card.page) {
            const step = previous && previous.total === card.total && card.page === previous.page + 1 ?
                (now - previous.at) / 1000 : 0;
            const seconds = step >= 0.5 ? (previous.seconds ? previous.seconds * 0.65 + step * 0.35 : step) : 0;
            tile[rateKey] = { page: card.page, total: card.total, at: now, seconds };
        }
        if (Number.isFinite(card.etaSeconds) && card.etaSeconds >= 0) return timeLeft(card.etaSeconds);
        const each = tile[rateKey].seconds;
        return each ? timeLeft((card.total - card.page) * each) : t('cards.estimating');
    }

    // The pictures come after the last page. An importer that counts them ("import: pictures N/M") gets a
    // bar and the time left; the 0.2.9 runtime's prints nothing until it is done, so a moving bar says
    // it still works.
    function paintCardPictures(tile, locale, prefix) {
        const card = tile.cards;
        const counted = Number.isSafeInteger(card.pictureTotal) && Number.isSafeInteger(card.pictures);
        const pagesDone = card.total > 0 && card.page >= card.total;
        const shown = !cardsWithoutPictures(tile) && !!card.busy &&
            (counted ? card.pictureTotal > 0 : pagesDone && !Number.isSafeInteger(card.elapsedSeconds));
        $(prefix + 'cards-pictures-row').hidden = !shown;
        const bar = $(prefix + 'cards-pictures');
        if (!shown) {
            tile.pictureRate = null;
            bar.removeAttribute('value');
            return;
        }
        if (!counted) {
            bar.removeAttribute('value');
            $(prefix + 'cards-pictures-text').textContent = t('cards.picturesWaiting');
            return;
        }
        bar.setAttribute('max', String(card.pictureTotal));
        bar.setAttribute('value', String(card.pictures));
        const number = new Intl.NumberFormat(locale);
        const text = t('cards.pictures', { done: number.format(card.pictures), total: number.format(card.pictureTotal) });
        const left = prefix && tile.game.cardChecks ? '' : picturesLeft(tile, card);
        $(prefix + 'cards-pictures-text').textContent = left ? text + ' · ' + left : text;
    }

    // The importer waits 0.75 s between requests (about 70 pictures a minute): the first estimate. After
    // a few downloads, the pace this import has shown.
    function picturesLeft(tile, card) {
        const remaining = card.pictureTotal - card.pictures;
        if (remaining <= 0) return '';
        const now = Date.now();
        const rate = tile.pictureRate;
        if (!rate || rate.total !== card.pictureTotal || card.pictures < rate.count) {
            tile.pictureRate = { at: now, count: card.pictures, total: card.pictureTotal };
        }
        const start = tile.pictureRate;
        const done = card.pictures - start.count, elapsed = (now - start.at) / 1000;
        const minimum = tile.desc.features.preview ? 1 : 5;
        const measured = done >= minimum && elapsed >= minimum;
        if (!measured && tile.desc.features.preview) return t('cards.estimating');
        return timeLeft(remaining * (measured ? elapsed / done : 0.86));
    }

    function timeLeft(seconds) {
        const minutes = Math.ceil(seconds / 60);
        if (seconds < 60) return t('cards.leftUnderMinute');
        if (minutes < 60) return t('cards.leftMinutes', { minutes });
        return t('cards.leftHours', { hours: Math.floor(minutes / 60), minutes: minutes % 60 });
    }

    async function refreshCards(tile = cur()) {
        if (tile.desc.features.preview) return;
        if (!tile.desc.features.cardImport) {
            tile.cards = {};
            return;
        }
        tile.cards = await run('get-card-import', { game: tile.desc.key }) || {};
        paintHome();
        if (!tile.followingCards && cardWork(tile)) followCards(tile).catch(console.error);
    }

    function cardWork(tile) {
        return tile.cards.busy || tile.cards.paused || tile.cards.resuming;
    }

    async function followCards(tile) {
        tile.followingCards = true;
        try {
            while (cardWork(tile)) {
                await sleep(250);
                await refreshCards(tile);
            }
        } finally {
            tile.followingCards = false;
        }
        await gameState(tile);
    }

    async function startCards(tile = cur()) {
        if (!tile.desc.features.cardImport || !cardsSupported(tile) || tile.startingCards || cardWork(tile)) return;
        tile.startingCards = true;
        paintHome();
        try {
            const result = await run('start-card-import', { game: tile.desc.key });
            await refreshCards(tile);
            if (result !== 'started') tile.cards.result = result || 'launch';
        } catch (error) {
            tile.cards.result = 'launch';
            throw error;
        } finally {
            tile.startingCards = false;
            paintHome();
        }
    }

    async function offerCardImport(tile) {
        const card = tile.cards;
        if (tile.desc.key !== show23Game.key || !tile.desc.features.cardImport || !isCurrent(tile) || state.settings.cardsOffered ||
            state.settings.offline || state.settings.offlineSaved || card.date ||
            !tile.game.ready || state.page !== 'setup') return;
        state.settings.cardsOffered = true;
        await run('save-setting', { key: 'cardsOffered', value: 'true' });
        if (await confirmCardDownload(tile, 'cards.offer')) {
            if (isCurrent(tile)) showPage('game');
            void startCards(tile).catch(() => window.showToast(t('cards.launch'), 'error'));
        }
    }

    // ---- setup ----

    function setInput(field, value, show24Source = null) {
        if (field === 'base' && cur().desc.key === 'show24intl') cur().inputs.show24Source = show24Source;
        cur().inputs[field] = value || '';
        $(field + '-path').value = cur().inputs[field];
    }

    async function show24Base(tile, select) {
        const button = $('base-show24');
        if (!select) button.hidden = true;
        if (tile.desc.key !== 'show24intl' || tile.page !== 'setup' || (select && (tile.setupBusy || button.hidden))) return;
        const inputs = tile.inputs;
        const previous = inputs.base;
        // Recheck on click. A manual choice or a new setup session wins over a late reply.
        const source = await run('get-show24intl-base').catch(() => null);
        if (!isCurrent(tile) || state.page !== 'setup' || tile.setupView !== 'picker' ||
            tile.inputs !== inputs || (select && (tile.setupBusy || inputs.base !== previous))) return;
        button.hidden = !source?.path;
        if (!select) return;
        if (button.hidden) {
            if (inputs.show24Source) {
                setInput('base', '');
                setupInputsChanged();
            }
            $('base-choose').focus();
            window.showToast(t('setup.show24Unavailable'), 'error');
            return;
        }
        setInput('base', source.path, source);
        setupInputsChanged();
    }

    function setupInputsChanged() {
        const tile = cur();
        const base = tile.inputs.base;
        $('setup-continue').disabled = tile.setupBusy || !base || !tile.inputs.install;
        $('update-clear').disabled = !tile.inputs.update;
        const packageMode = tile.sourceKind === 'package';
        $('setup-unpacker').hidden = !packageMode;
        paintUnpacker();
        $('base-choose').textContent = t(packageMode ? 'setup.package' : 'setup.folder');
        status('base-hint', tile.inputs.show24Source?.installedCopy ? t('setup.show24Inside') :
            base ? t(packageMode ? 'setup.packageSelected' : 'setup.folderSelected',
            { name: base.split(/[\\/]/).filter(Boolean).pop() }) : '');
    }

    function paintUnpacker() {
        for (const view of ['setup', 'settings']) {
            $(view + '-unpacker-path').value = state.settings.unpacker || state.settings.bundledUnpacker || '';
            $(view + '-unpacker-clear').disabled = !state.settings.unpacker;
        }
    }

    // Shows the shown tile's Set up view: its choices, or the progress of its running or last setup.
    function paintSetup() {
        const tile = cur();
        $('show26-setup-picker').hidden = true;
        if (tile.desc.features.preview) {
            if (tile.setupView === 'progress') renderStage(tile.setupReply);
            else paintPreviewSetup(tile);
            return;
        }
        for (const field of ['base', 'update', 'install']) $(field + '-path').value = tile.inputs[field];
        // A game set up only from unpacked folders shows no package choice, for the base or the update.
        const foldersOnly = tile.desc.features.setupPackages === false;
        if (foldersOnly) tile.sourceKind = 'folder';
        $('base-kind').hidden = foldersOnly;
        $('update-package').hidden = foldersOnly;
        setRadio('base-kind', tile.sourceKind);
        if (tile.setupView === 'progress') renderStage(tile.setupReply);
        else showPicker();
    }

    // Before Set up, the version that waits for it counts: Show 21's or 22's may bring Diamond Dynasty.
    function offlineNote(tile) {
        return t(tile.desc.key === 'show24intl' ? 'game.intlDemo' :
            !tile.game.setUp && window.GameChannelView?.info(tile.desc.key)?.newService ? 'game.cardsBeta' : 'game.offlineDemo');
    }

    // A game with cards is no offline demo any more.
    function paintOfflineNote(tile) {
        status('offline-demo', tile.desc.updateVersion === '' && !cardsSupported(tile) ? offlineNote(tile) : '');
    }

    function showPicker(focusId) {
        const tile = cur();
        tile.setupView = 'picker';
        $('setup-picker').hidden = false;
        $('setup-progress').hidden = true;
        $('setup-title').textContent = t('setup.title', { game: tile.desc.displayName });
        const baseOnly = tile.desc.updateVersion === '';
        $('setup-lede').textContent = !baseOnly ? t('setup.intro') : cardsSupported(tile) ? t('setup.baseOnly') :
            t('setup.baseOnly') + ' ' + offlineNote(tile);
        $('setup-update').hidden = baseOnly;
        $('setup-install-step').textContent = baseOnly ? '2' : '3';
        $('setup-update-label').textContent = baseOnly ? '' : t('setup.update', { version: tile.desc.updateVersion });
        show24Base(tile, false);
        setupInputsChanged();
        if (focusId) $(focusId).focus();
    }

    function openSetup(packageVersion = '', opener = 'setup-open') {
        const tile = cur();
        if (windowsOnly(tile) || tile.setupBusy) return;
        tile.setupOpener = opener;
        if (tile.desc.features.preview) {
            const draftDump = packageVersion && state.page === 'setup' ? tile.inputs.dump : '';
            tile.inputs = { dump: draftDump || tile.game.sourcePath || '', runtime: '', freshRun: false, packageVersion };
            tile.setupView = 'picker';
            tile.setupReply = null;
            $('show26-advanced').open = false;
            showPage('setup');
            paintPreviewSetup(tile);
            $('show26-dump-pick').focus();
            return;
        }
        tile.sourceKind = 'folder';
        tile.inputs = { base: '', update: '', install: tile.game.folder || '' };
        for (const field of ['base', 'update', 'install']) $(field + '-path').value = tile.inputs[field];
        setRadio('base-kind', tile.sourceKind);
        showPage('setup');
        showPicker(tile.desc.key === 'show24intl' ? 'base-choose' : 'base-folder');
    }

    function paintPreviewSetup(tile, focus = false) {
        tile.setupView = 'picker';
        $('setup-picker').hidden = true;
        $('setup-progress').hidden = true;
        $('show26-setup-picker').hidden = false;
        $('setup-title').textContent = t('setup.title', { game: tile.desc.displayName });
        const { packageVersion, runtime } = tile.inputs;
        $('setup-lede').textContent = t(packageVersion ?
            (tile.game.runtimePath ? 'show26.updateIntro' : 'show26.cachedIntro') : 'show26.setupIntro', {
            version: packageVersion
        });
        $('show26-advanced').hidden = !!packageVersion;
        for (const field of ['dump', 'runtime']) {
            $('show26-' + field + '-path').value = tile.inputs[field] || '';
            $('show26-' + field + '-pick').disabled = tile.setupBusy;
        }
        $('show26-setup-start').disabled = tile.setupBusy || !tile.inputs.dump;
        $('show26-runtime-clear').disabled = tile.setupBusy || !runtime;
        const deepFolder = tile.game.deepFolder;
        $('show26-deep-folder').hidden = !deepFolder;
        $('show26-deep-folder').textContent = deepFolder
            ? t('show26.deepFolder', { path: deepFolder.path }) : '';
        $('show26-setup-destination').textContent = t(runtime || (!packageVersion && tile.game.manualPackage) ?
            'show26.manualDestination' : 'show26.destination');
        $('show26-fresh-run-row').hidden = !tile.game.runtimePath || !!packageVersion;
        $('show26-fresh-run').checked = !!tile.inputs.freshRun;
        $('show26-fresh-run').disabled = tile.setupBusy;
        if (focus) $('show26-dump-pick').focus();
    }

    // A Show 26 Setup folder, picked or typed: both go through here, so the text behaves as if chosen.
    function usePreviewPath(field, path) {
        const tile = cur();
        if (!path || !tile || !isCurrent(tile) || tile.setupBusy || state.page !== 'setup') return false;
        tile.inputs[field] = path;
        tile.setupReply = null;
        paintPreviewSetup(tile);
        return true;
    }

    // An empty field keeps the recorded folder, as the folder picker's Cancel does.
    function commitPreviewPath(field) {
        const tile = cur();
        if (tile?.desc.features.preview && isCurrent(tile) && state.page === 'setup')
            usePreviewPath(field, $('show26-' + field + '-path').value) || paintPreviewSetup(tile);
    }

    async function previewTask(tile, action, payload) {
        let reply = await run(tile.desc.commands[action], payload);
        while (reply?.busy) {
            await sleep(250);
            reply = await run(tile.desc.commands[action + 'Status']);
        }
        return reply || { message: t('support.error') };
    }

    async function preparePreview(download) {
        const tile = cur();
        if (!tile.desc.features.preview || tile.setupBusy || !tile.inputs.dump) return;
        state.lastSetupGame = tile.desc.key;
        tile.setupBusy = true;
        tile.cancelRequested = false;
        showStage(tile, null);
        paintHome();
        try {
            const payload = { ...tile.inputs };
            if (download?.downloadFiles) Object.assign(payload, download);
            let reply;
            for (;;) {
                tile.importingDownload = !!payload.downloadFiles;
                reply = await run(tile.desc.commands.setup, payload);
                while (reply?.busy) {
                    showStage(tile, reply);
                    await sleep(160);
                    reply = await run(tile.desc.commands.setupStatus);
                }
                const queued = tile.queuedDownload;
                tile.queuedDownload = null;
                if (queued && (reply?.canceled || (!reply?.succeeded && reply?.step === 1))) {
                    tile.cancelRequested = false;
                    Object.assign(payload, queued);
                    continue;
                }
                if (!reply?.confirmFresh) break;
                const choice = await window.showMessageBox(t('show26.freshTitle'),
                    t('show26.freshWarning', { version: reply.previousVersion }),
                    [{ label: t('common.cancel'), cancel: true }, t('setup.continue')]);
                if (choice !== 1) {
                    reply = { canceled: true };
                    break;
                }
                payload.confirmFresh = reply.confirmFresh;
            }
            if (reply?.canceled) {
                tile.setupView = 'picker';
                return;
            }
            showStage(tile, reply || {});
            if (reply?.succeeded) {
                tile.inputs.freshRun = false;
                tile.cards = {};
            }
            await gameState(tile);
        } finally {
            tile.setupBusy = false;
            tile.importingDownload = false;
            tile.queuedDownload = null;
            if (isCurrent(tile) && tile.setupView === 'picker') paintPreviewSetup(tile, state.page === 'setup');
            paintHome();
            void window.GameChannelView?.reread();
        }
    }

    async function usePreviewDownload(tile, offer, files) {
        if (!isCurrent(tile) || state.page !== 'setup') return;
        const download = { downloadVersion: offer.downloadVersion, downloadFiles: files };
        if (!tile.setupBusy) return preparePreview(download);
        if (tile.setupReply?.step !== 1 || tile.importingDownload) return;
        tile.queuedDownload = download;
        await run(tile.desc.commands.cancelSetup, { downloadOnly: true });
    }

    async function runPreviewCardTask(tile, operation, start, poll) {
        const guarded = tile.game.cardChecks;
        const hadCards = !!tile.game.cardContent?.catalogue;
        tile.startingCards = true;
        tile.cardDetails = false;
        tile.cards = { operation, hadCards, busy: true, elapsedSeconds: 0 };
        paintHome();
        if (guarded && isCurrent(tile)) $('show26-cancel-cards').focus();
        const request = async command => {
            if (!guarded) return run(command);
            let timer;
            try {
                return await Promise.race([run(command), new Promise(resolve => { timer = setTimeout(resolve, 15000); })]);
            } finally {
                clearTimeout(timer);
            }
        };
        try {
            const started = Date.now();
            let canceledAt;
            let reply = await request(start);
            for (;;) {
                if (guarded) {
                    const now = Date.now();
                    if (tile.cards.canceling || reply?.canceling) canceledAt ??= now;
                    const stalled = reply?.busy && ((operation === 'check' && now - started >= 75000) ||
                        (canceledAt !== undefined && now - canceledAt >= 15000));
                    if (typeof reply?.busy !== 'boolean' || stalled) {
                        await request(tile.desc.commands.cancelCards);
                        reply = {busy: false, result: canceledAt !== undefined ? 'canceled' : 'failed', log: reply?.log};
                    }
                }
                tile.cards = { ...(reply || { result: 'failed' }), operation, hadCards };
                paintHome();
                if (!tile.cards.busy) break;
                await sleep(250);
                reply = await request(poll);
            }
        } catch (error) {
            tile.cards = { operation, hadCards, result: 'failed' };
            throw error;
        } finally {
            tile.startingCards = false;
            await gameState(tile);
        }
        return tile.cards;
    }

    function focusPreviewCards(tile, ...ids) {
        if (!isCurrent(tile) || state.page !== 'game') return;
        const target = [...ids, 'show26-verify-cards', 'show26-fetch-cards', 'play'].map($)
            .find(button => !button.hidden && !button.disabled);
        target?.focus();
    }

    async function fetchPreviewCards() {
        const tile = cur();
        if (!tile.desc.features.preview || $('show26-fetch-cards').disabled || tile.confirmingCards) return;
        if (tile.game.cardChecks) {
            const direct = previewCardsNeedUpdate(tile.cards);
            const mode = previewCardMode(tile.game.cardContent);
            if (!direct && mode === 'update') {
                const report = await runPreviewCardTask(tile, 'check', 'check-show26-cards', 'get-show26-card-check');
                if (!report.check || !isCurrent(tile) || state.page !== 'game') {
                    focusPreviewCards(tile, 'show26-fetch-cards');
                    return;
                }
                const {new_cards: count, local_list_date: listDate, local_cards: cards} = report.check;
                const locale = window.LauncherI18n.getLanguage();
                const date = cardImportDate({cards, date: listDate?.slice(0, 10), finished: listDate}, locale);
                const notNow = {label: t('launcherUpdate.notNow'), cancel: true};
                const message = count ? cardQuantity('new', count, locale, new Intl.NumberFormat(locale)) :
                    t(date ? 'show26Cards.noNewDate' : 'show26Cards.noNew', {date});
                const buttons = count ? [t('show26Cards.update'), notNow] : [notNow, t('show26Cards.anyway')];
                tile.confirmingCards = true;
                let choice;
                try {
                    choice = await window.showMessageBox(t('show26Cards.update'), message + ' ' + t('show26Cards.duration'), buttons);
                } finally {
                    tile.confirmingCards = false;
                    focusPreviewCards(tile, 'show26-fetch-cards');
                }
                if (choice !== (count ? 0 : 1)) return;
            }
            if (!direct && mode === 'first' && !await confirmCardDownload(tile)) {
                focusPreviewCards(tile, 'show26-fetch-cards');
                return;
            }
        } else if (!completedCardImport(tile) && !await confirmCardDownload(tile)) return;
        if (!isCurrent(tile) || $('show26-fetch-cards').disabled) return;
        await runPreviewCardTask(tile, 'download', tile.desc.commands.cards, tile.desc.commands.cardsStatus);
        if (tile.game.cardChecks) focusPreviewCards(tile, 'show26-fetch-cards');
    }

    async function verifyPreviewCards(repair = false) {
        const tile = cur();
        const button = $(repair ? 'show26-card-repair' : 'show26-verify-cards');
        if (!tile.desc.features.preview || !tile.game.cardChecks || button.hidden || button.disabled) return;
        if (repair) await runPreviewCardTask(tile, 'repair', 'repair-show26-cards', 'get-show26-card-repair');
        else await runPreviewCardTask(tile, 'verify', 'verify-show26-cards', 'get-show26-card-verify');
        focusPreviewCards(tile, 'show26-card-details', 'show26-card-repair', 'show26-verify-cards');
    }

    async function pickPackage(title) {
        return run('browse-file', { title: t(title), filters: [{ name: t('setup.packageFilter'), pattern: '*.pkg' }] });
    }

    function spaceText(bytes) {
        if (bytes < 1024 ** 2) return new Intl.NumberFormat(window.LauncherI18n.getLanguage()).format(bytes) + ' B';
        const gib = bytes / (1024 ** 3);
        const format = new Intl.NumberFormat(window.LauncherI18n.getLanguage(), { maximumFractionDigits: 2 });
        return gib >= 1 ? format.format(gib) + ' GiB' : format.format(gib * 1024) + ' MiB';
    }

    function show26Progress({done, total, speed}, percent) {
        const [divisor, unit] = total >= 1e6 ? [1e6, 'megabyte'] :
            total >= 1e3 ? [1e3, 'kilobyte'] : [1, 'byte'];
        const language = window.LauncherI18n.getLanguage();
        const digits = { maximumFractionDigits: divisor !== 1 && total / divisor < 10 ? 1 : 0 };
        const text = t('show26.progress', {
            done: new Intl.NumberFormat(language, digits).format(done / divisor),
            total: new Intl.NumberFormat(language, { ...digits, style: 'unit', unit }).format(total / divisor),
            percent: new Intl.NumberFormat(language, { style: 'percent' }).format(percent / 100)
        });
        return window.LauncherI18n.downloadProgress(text, {done, total, speed});
    }

    function findingText(row) {
        const [scope, field] = row.id.split('.');
        const values = row.values || {};
        const part = t(values.part === 'update' ? 'checks.updateSource' : 'checks.baseSource');
        if (scope === 'unpack') {
            if (field === 'inPlace') return t('inPlace.usingFolder');
            return t('package.' + (field === 'program' ? 'runningProgram' : field), values);
        }
        if (scope === 'settings' || scope === 'finish') return t('inPlace.' +
            (scope === 'settings' && field !== 'written' ? (field === 'tree' ? 'settingsTree' : 'settingsRecord') : field));
        if (scope === 'verify') {
            const suffix = field === 'directory' ? { passed: 'directoryMatch', failed: 'directoryShort', notice: 'directoryExtra' }[row.state]
                : field === 'executable' ? (row.state === 'passed' ? 'executableMatch' : 'executableChanged')
                : field === 'record' ? 'recordInvalid' : field;
            return t('inPlace.' + suffix, {
                part, name: values.name,
                difference: spaceText(values.difference || 0), actual: spaceText(values.actual || 0), expected: spaceText(values.expected || 0)
            });
        }
        const ok = row.state === 'passed';
        const reason = values.reason;
        const source = t(scope === 'update' ? 'checks.updateSource' : 'checks.baseSource');
        const details = { ...values, source };
        if (scope === 'check') return t('checks.' + field);
        if (scope === 'install') {
            switch (field) {
                case 'local': return t(ok ? 'checks.local' : 'checks.notLocal');
                case 'overlap': return t(ok ? 'checks.separate' : reason === 'settings' ? 'checks.settingsOverlap' : 'checks.overlap');
                case 'writable':
                    if (row.state === 'later') return t('checks.writableLater');
                    return t(ok ? 'checks.writable' : reason === 'link' ? 'checks.destinationLink'
                        : reason === 'directory' ? 'checks.destinationDirectory' : 'checks.unwritable');
                case 'space':
                    if (reason === 'size') return t('checks.estimateFailed');
                    if (reason === 'unreadable') return t('checks.spaceUnknown');
                    return t(values.kind === 'in_place' ? (ok ? 'inPlace.spaceOk' : 'inPlace.spaceLow') :
                        (ok ? 'checks.spaceOk' : 'checks.spaceLow'), {
                        needed: spaceText(values.needed), available: spaceText(values.available), drive: values.drive
                    });
            }
        }
        switch (field) {
            case 'kind':
                if (ok) return t(values.kind === 'folder' ? 'checks.folder' : 'checks.package', details);
                return t({
                    missing: 'checks.missingSource', link: 'checks.sourceLink',
                    expectedFolder: 'checks.expectedFolder', expectedFile: 'checks.expectedPackage'
                }[reason] || 'checks.unreadableSource', details);
            case 'complete':
                if (ok) return t(values.kind === 'folder' ? 'checks.folderMeasured' : 'checks.fileComplete', details);
                return t({
                    truncated: 'checks.truncated', magic: 'checks.badMagic', folder: 'checks.badFolder',
                    unreadable: 'checks.unreadableSource'
                }[reason] || 'checks.badLayout', details);
            case 'metadata':
                if (ok) return t('checks.metadata', details);
                if (reason === 'folderMissing') {
                    const missing = t('checks.metadataFolderMissing', details);
                    return values.suggest ? missing + ' ' + t('checks.metadataFolderTry', { path: values.suggest }) : missing;
                }
                return t({
                    missing: 'checks.metadataMissing', encrypted: 'checks.metadataEncrypted', link: 'checks.metadataLink'
                }[reason] || 'checks.metadataInvalid', details);
            case 'type': return t(ok ? 'checks.packageType' : 'checks.wrongPackageType', details);
            case 'content': return t(ok ? 'checks.content' : 'checks.wrongContent', details);
            case 'title': return t(ok ? 'checks.title' : 'checks.wrongTitle', details);
            case 'category': return t(ok ? (scope === 'base' ? 'checks.baseCategory' : 'checks.updateCategory')
                : (scope === 'base' ? 'checks.wrongBaseCategory' : 'checks.wrongUpdateCategory'));
            case 'version': return t(ok ? (scope === 'base' ? 'checks.baseVersion' : 'checks.updateVersion') : 'checks.wrongVersion', details);
            case 'executable':
                if (row.state === 'later') return t('checks.executableLater', details);
                if (ok) return t('checks.executable', details);
                return t({
                    digest: 'checks.unknownExecutable', missing: 'checks.missingExecutable',
                    link: 'checks.executableLink'
                }[reason] || 'checks.unreadableExecutable', details);
            case 'matches': return t(ok ? 'checks.matches' : 'checks.different');
            case 'offline': return t('checks.offlineUpdate');
            default: return t('checks.internal');
        }
    }

    function showChecklist(rows, listId, sectionId) {
        const list = $(listId);
        list.textContent = '';
        $(sectionId).hidden = !rows.length;
        const symbols = { passed: 'check', failed: 'alert', notice: 'info', later: 'right' };
        return rows.map(row => {
            const text = findingText(row);
            const state = Object.hasOwn(symbols, row.state) ? row.state : 'failed';
            const description = t('checks.' + state);
            const item = make('li', 'check-finding ' + state);
            item.innerHTML = '<svg class="icon" aria-hidden="true" viewBox="0 0 24 24"><use href="#icon-' + symbols[state] + '"></use></svg>';
            item.appendChild(make('span', 'check-state', description));
            item.appendChild(make('span', 'check-text', text));
            list.appendChild(item);
            return description + ' — ' + text;
        });
    }

    // Records a tile's setup reply and shows it when that tile is the one on screen.
    function showStage(tile, reply) {
        tile.setupView = 'progress';
        tile.setupReply = reply;
        if (isCurrent(tile)) renderStage(reply, true);
    }

    function renderStage(reply, latest = false) {
        const tile = cur();
        const preview = tile.desc.features.preview;
        const busy = reply?.busy ?? !reply;
        const stageNames = ['check', 'unpack', 'verify', 'settings', 'carry', 'finish'];
        const previewLabels = ['show26.checkGame', 'show26.download', 'show26.verifyPackage', 'show26.prepare', 'show26.carry', 'setup.stageFinish'];
        const sharedLabels = ['setup.stageCheck', 'setup.stageUnpack', 'setup.stageVerify', 'setup.stageSettings', '', 'setup.stageFinish'];
        const step = reply?.step ?? 0;
        const stages = preview ? Object.fromEntries(stageNames.map((name, index) => [name, { state:
            index === 1 && step > 1 && !reply?.total ? 'not_needed' :
                index < step || reply?.succeeded ? 'done' : index === step ? (busy ? 'running' : 'failed') : 'waiting'
        }])) : reply?.stages || { check: { state: busy ? 'running' : 'failed', findings: busy ? [] : [{ id: 'check.internal', state: 'failed' }] } };
        const finished = stages.finish?.state === 'done';
        const unpackStop = stages.unpack?.state === 'stopped';
        const states = { waiting: 'todo', running: 'current', done: 'done', not_needed: 'not-needed', stopped: 'stopped', failed: 'failed' };
        $('setup-picker').hidden = true;
        $('show26-setup-picker').hidden = true;
        $('setup-progress').hidden = false;
        $('setup-stages').classList.toggle('has-carry', !!(preview && reply?.carrying));
        $('setup-title').textContent = t(busy ? 'setup.settingUp' : finished ? 'inPlace.setupComplete' : 'setup.stopped',
            { game: tile.desc.displayName });
        $('setup-lede').textContent = '';
        for (const node of $('setup-stages').querySelectorAll('[data-stage]')) {
            const stage = node.dataset.stage;
            node.hidden = stage === 'carry' && !(preview && reply?.carrying);
            if (node.hidden) {
                node.className = 'stage';
                continue;
            }
            const index = stageNames.indexOf(stage);
            node.querySelector('.stage-name').textContent = t((preview ? previewLabels : sharedLabels)[index]);
            const outcome = stages[stage];
            const kind = states[outcome?.state || 'waiting'];
            node.className = 'stage ' + kind;
            node.querySelector('.glyph').setAttribute('d', kind === 'done' ? 'm10 16 4 4 8-8' : kind === 'not-needed' ? 'M10 16h12' : 'M16 10v7m0 4v.1');
            const detail = outcome?.findings?.find(row => row.state === 'passed');
            const label = t({
                done: 'setup.done', failed: 'setup.failed', current: !preview && stage === 'check' ? 'setup.checkingInputs' : 'inPlace.working',
                stopped: 'setup.stopped', 'not-needed': 'inPlace.notNeeded', todo: busy ? 'setup.waiting' : 'setup.notStarted'
            }[kind]);
            node.querySelector('.stage-sub').textContent = detail && (stage === 'unpack' || stage === 'settings')
                ? label + ' · ' + findingText(detail) : label;
        }
        $('setup-pending').hidden = !busy;
        const transferring = preview && busy && step === 1 && reply?.total > 0;
        const work = preview && busy && reply?.work ? window.LauncherI18n.show26Work(reply.work) : null;
        const percent = transferring ? Math.min(100, Math.floor(100 * reply.done / reply.total)) : work?.percent;
        const measured = percent !== undefined;
        $('setup-pending').setAttribute('aria-busy', String(busy && !measured));
        if (measured) $('setup-pending').setAttribute('aria-valuenow', String(percent));
        else $('setup-pending').removeAttribute('aria-valuenow');
        $('setup-progress-bar').style.width = measured ? percent + '%' : '';
        $('cancel-unpack').hidden = !reply?.canCancel;
        $('cancel-unpack').disabled = tile.cancelRequested;
        const program = stages.unpack?.findings?.find(row => row.id === 'unpack.program');
        status('running-unpacker', busy && program ? findingText(program) : '');
        const extraction = reply?.unpackProgress;
        status('unpack-progress', transferring ? show26Progress(reply, percent) : work ? work.text :
            busy && extraction ? t('package.progress', {
            elapsed: extraction.elapsed, written: spaceText(extraction.written), expected: spaceText(extraction.expected)
        }) : '');
        const note = preview ? window.LauncherI18n.show26SetupError(reply) || reply?.message || '' : t('setup.stopNote');
        $('setup-stop-note').hidden = preview ? !note : tile.sourceKind === 'package';
        $('setup-stop-note').textContent = note;
        $('setup-alert').hidden = busy || finished;
        $('setup-save-logs').hidden = busy || finished || unpackStop;
        window.DownloadedFile?.render($('setup-zip-import'), { ...reply, blocked: busy && tile.importingDownload }, {
            enabled: preview && !finished && (step === 1 || !busy),
            showAssets: true,
            choose: files => usePreviewDownload(tile, reply, files),
            release: () => run('open-game-release', { game: 'show26', version: reply.downloadVersion })
        });
        $('setup-alert').classList.toggle('is-stopped', unpackStop);
        $('setup-stop-icon').setAttribute('href', unpackStop ? '#icon-info' : '#icon-alert');
        $('setup-failure-actions').hidden = busy;
        $('setup-retry').hidden = unpackStop || finished;
        $('setup-edit').hidden = finished;
        $('setup-done').hidden = !finished;

        const firstFailure = Object.values(stages).flatMap(stage => stage.findings || []).find(row => row.state === 'failed');
        const stop = stages.unpack?.findings?.find(row => row.state === 'later');
        const message = preview ? (busy || finished ? '' :
            t('show26.' + ['gameError', 'downloadError', 'verifyError', 'prepareError', 'carryError', 'finishError'][step])) :
            (unpackStop && stop) ? findingText(stop) : firstFailure ? findingText(firstFailure) : '';
        $('setup-status').textContent = message;
        const input = showChecklist(stages.check?.findings || [], 'setup-findings', 'setup-checklist');
        const verification = showChecklist(stages.verify?.findings || [], 'setup-verify-findings', 'setup-verification');
        const other = ['unpack', 'settings', 'finish'].flatMap(stage => (stages[stage]?.findings || []).map(findingText));
        const accepted = preview && !busy && Array.isArray(reply?.metadataAcceptances) ? reply.metadataAcceptances : [];
        const metadata = $('setup-metadata-lines');
        metadata.textContent = '';
        $('setup-metadata').hidden = !finished || !accepted.length;
        if (finished) {
            for (const line of accepted) metadata.appendChild(make('li', 'check-text', line));
        }
        const details = [...new Set([message, reply?.message, reply?.prepareDetails, ...accepted, reply?.log,
            ...input, ...verification, ...other].filter(Boolean))].join('\n');
        tile.setupDetails = preview ? redactProfilePaths(details) : details;
        if (latest && !busy && state.page === 'setup') $(finished ? 'setup-done' : unpackStop ? 'setup-edit' : 'setup-retry').focus();
    }

    async function submitSetup() {
        const tile = cur();
        if (tile.setupBusy || !tile.inputs.base || !tile.inputs.install) return;
        state.lastSetupGame = tile.desc.key;
        const commands = tile.desc.commands;
        tile.setupBusy = true;
        let finished = false;
        try {
            showStage(tile, null);
            const payload = {
                kind: tile.sourceKind, base: tile.inputs.base,
                ...(tile.desc.updateVersion ? { update: tile.inputs.update } : {}), install: tile.inputs.install,
                displayedUnpacker: $('setup-unpacker-path').value
            };
            for (;;) {
                tile.cancelRequested = false;
                if (isCurrent(tile)) $('cancel-unpack').disabled = false;
                let reply = await run(commands.setup, { ...payload });
                while (reply?.busy) {
                    reply = await run(commands.setupStatus);
                    if (reply?.busy) { showStage(tile, reply); await sleep(160); }
                }
                if (reply?.canceled) {
                    tile.setupView = 'picker';
                    if (isCurrent(tile)) showPicker('base-choose');
                    break;
                }
                showStage(tile, reply || {});
                finished = reply?.stages?.finish?.state === "done";
                const decision = reply?.stages?.unpack?.findings?.find(row =>
                    ['unpack.consent', 'unpack.existing', 'unpack.preview'].includes(row.id));
                if (!decision || reply.stages.unpack.state !== 'stopped') break;
                const cancel = { label: t('common.cancel'), cancel: true };
                if (decision.id === 'unpack.existing') {
                    const choice = await window.showMessageBox(t('package.existingTitle'), findingText(decision),
                        [cancel, t('package.keep'), t('package.replace')]);
                    if (choice !== 1 && choice !== 2) break;
                    payload.existingCopy = choice === 1 ? 'keep' : 'replace';
                } else if (decision.id === 'unpack.consent') {
                    const choice = await window.showMessageBox(t('package.consentTitle'), findingText(decision),
                        [cancel, t('package.run')]);
                    if (choice !== 1) break;
                    payload.unpackerConsent = decision.values.consent;
                    payload.displayedUnpacker = decision.values.path;
                } else {
                    payload.displayedUnpacker = decision.values.path;
                    $('setup-unpacker-path').value = payload.displayedUnpacker;
                    if (await window.showMessageBox(t('package.program'), findingText(decision),
                        [cancel, t('setup.continue')]) !== 1) break;
                }
            }
            await gameState(tile);
        } catch (error) {
            console.error(error);
            showStage(tile, {});
        } finally {
            tile.setupBusy = false;
            if (isCurrent(tile)) setupInputsChanged();
        }
        if (finished) {
            await window.GameChannelView?.reread();
            if (tile.game.runtimeUnavailable) {
                tile.page = 'game';
                if (isCurrent(tile) && state.page === 'setup') {
                    showPage('game');
                    $('home-runtime-download').scrollIntoView?.({ block: 'nearest' });
                }
            }
            await offerCardImport(tile);
        }
    }

    function beginVerification(tile) {
        tile.verifying = true;
        tile.verifyFindings = [];
        tile.gameStatus = t('game.verifying');
        if (isCurrent(tile)) {
            $('verify').disabled = true;
            showChecklist([], 'game-verify-findings', 'game-verification');
            status('game-status', tile.gameStatus);
        }
    }

    async function verify() {
        const tile = cur();
        if (windowsOnly(tile) || tile.choosingInstall) return;
        const commands = tile.desc.commands;
        beginVerification(tile);
        try {
            const started = await run(commands.verify);
            if (tile.desc.features.preview && started && !started.busy) {
                tile.gameStatus = started.message || t('support.error');
                if (isCurrent(tile)) status('game-status', tile.gameStatus);
                await gameState(tile);
                return;
            }
            for (let attempt = 0; attempt < 1800; attempt++) {
                const result = await run(commands.verifyStatus) || {};
                if (!result.busy) {
                    tile.gameStatus = result.message || t('support.error');
                    tile.verifyFindings = result.findings || [];
                    if (isCurrent(tile)) {
                        status('game-status', tile.gameStatus);
                        showChecklist(tile.verifyFindings, 'game-verify-findings', 'game-verification');
                    }
                    await gameState(tile);
                    break;
                }
                await sleep(500);
            }
        } finally {
            tile.verifying = false;
            paintHome();
        }
    }

    // ---- settings ----

    function paintRenderSize() {
        if (state.page !== 'gameSettings' || cur()?.desc.key !== 'show26') return;
        const render = state.show26Render || { value: 'full', blocked: true, reason: 'checking' };
        const select = $('show26-render-size');
        for (const option of select.options) {
            const size = option.value;
            option.disabled = render.needsCarryUpdate || !render.sizes?.includes(size);
            const label = size === 'full' ? t('show26Render.full') :
                (render.experimental?.includes(size) || (option.disabled && (size === '900p' || size === '720p')))
                    ? t('show26Render.experimental', { size }) : size;
            if (option.textContent !== label) option.textContent = label;
        }
        if (select.value !== (render.pending || render.value)) select.value = render.pending || render.value;
        select.disabled = !!(state.savingRenderSize || render.blocked);
        const needs = render.needsCarryUpdate ? t('show26Render.needsCarry') :
            !render.blocked && Array.from(select.options).some(option => option.disabled) ? t('show26Render.needs') : '';
        if ($('show26-render-needs').textContent !== needs) status('show26-render-needs', needs);
        const reason = state.savingRenderSize ? 'preparing' :
            render.reason || render.phase || (render.blocked && !render.needsCarryUpdate ? 'unavailable' : '');
        const result = reason && reason !== 'needsCarry' ? t('show26Render.' + reason) :
            window.LauncherI18n.show26SetupError(render) ||
                (render.message ? t('show26Render.failed') + ' ' + redactProfilePaths(render.message) : '');
        if ($('show26-render-result').textContent !== result) status('show26-render-result', result);
        // The launcher chose this size for the graphics card: say so once, for the rest of this Settings visit.
        if (render.autoSize && !state.renderAutoNote && !state.renderAutoDismissed) {
            state.renderAutoNote = render.autoSize;
            state.show26Render = { ...render, autoSize: undefined };
            run('ack-show26-render-auto').catch(console.error);
        }
        const note = state.renderAutoNote;
        // Cards up to 7 GB (show26::small_card_mib) also get a one-time suggestion to try 720p.
        const smaller = note && note.mib <= 7168 && note.size !== '720p' && (render.sizes || []).includes('720p');
        const autoText = note ? t('show26Render.autoSet', {
            size: note.size === 'full' ? t('show26Render.full') : note.size, gb: gigabytes(note.mib) }) +
            (smaller ? ' ' + t('show26Render.autoSmall') : '') : '';
        if ($('show26-render-auto').textContent !== autoText) status('show26-render-auto', autoText);
        paintShadows();
        paintSpreadLighting();
    }

    // "NVIDIA GeForce GTX 1660 Ti" reads as "GTX 1660 Ti"; a name without a model number keeps its family.
    function shortCardName(name) {
        let short = String(name || '').replace(/\((R|TM)\)/gi, '').replace(/\s+/g, ' ').trim();
        short = short.replace(/^(NVIDIA|AMD|ATI|Intel) /i, '');
        const model = short.replace(/^(GeForce|Radeon) /i, '');
        if (/\d/.test(model)) short = model;
        return short || String(name || '');
    }

    function gigabytes(mib) {
        const value = Number(mib) || 0;
        return value >= 1024 ? String(Math.round(value / 1024)) : String(Math.round(value / 102.4) / 10);
    }

    function paintShadows() {
        const shadows = state.show26Render?.shadows;
        const row = $('show26-shadows-row');
        row.hidden = !shadows?.offered;
        if (row.hidden) return;
        const value = state.savingShadows || shadows.value || 'auto';
        setRadio('show26-shadows', value);
        const automatic = shadows.auto || { checking: true };
        const explanation = value !== 'auto' ? '' : automatic.checking ? t('show26Shadows.autoChecking') :
            !automatic.detected ? t('show26Shadows.autoUndetected') :
                t(automatic.on ? 'show26Shadows.autoOn' : 'show26Shadows.autoOff',
                    { card: shortCardName(automatic.name), gb: gigabytes(automatic.mib) });
        if ($('show26-shadows-auto').textContent !== explanation) status('show26-shadows-auto', explanation);
        const failed = state.shadowsFailed ? t('show26Shadows.failed') : '';
        if ($('show26-shadows-result').textContent !== failed) status('show26-shadows-result', failed);
    }

    function paintSpreadLighting() {
        const lighting = state.show26Render?.spreadLighting;
        const row = $('show26-spread-lighting-row');
        row.hidden = lighting?.offered !== true;
        if (row.hidden) return;
        setRadio('show26-spread-lighting', state.savingSpreadLighting || (lighting.value === 'on' ? 'on' : 'off'));
        const failed = state.spreadLightingFailed ? t('show26Shadows.failed') : '';
        if ($('show26-spread-lighting-result').textContent !== failed) status('show26-spread-lighting-result', failed);
    }

    function progressDate(copy, time = false) {
        const locale = window.LauncherI18n.getLanguage();
        return new Intl.DateTimeFormat(locale === 'en' ? 'en-GB' : locale, { day: 'numeric', month: 'long',
            ...(time ? { year: 'numeric', hour: '2-digit', minute: '2-digit' } : {}) }).format(new Date(copy.made * 1000));
    }

    function paintProgress() {
        const info = state.show26Progress;
        const row = $('show26-progress-row');
        row.hidden = !info || cur()?.desc.key !== 'show26';
        if (row.hidden) return;
        const copies = info.copies || [];
        const warning = $('show26-progress-host');
        warning.hidden = !info.program;
        warning.textContent = info.program ? t('show26Progress.host', { program: info.program }) +
            (copies.length ? ' ' + t('show26Progress.hostCopies') : '') : '';
        const select = $('show26-progress-copy');
        const signature = window.LauncherI18n.getLanguage() + (info.preferred || '') +
            copies.map(copy => copy.id + (copy.lostSave ? '!' : '') + (copy.empty ? '-' : '')).join();
        if (select.dataset.copies !== signature) {
            const chosen = select.dataset.chosen;
            select.textContent = '';
            for (const copy of copies) {
                const option = make('option', '', progressDate(copy, true) +
                    (copy.kind ? ' · ' + t('show26Progress.' + copy.kind) : '') +
                    (copy.empty ? ' · ' + t('show26Progress.empty') : '') +
                    (copy.lostSave ? ' · ' + t('show26Progress.lostSave') : ''));
                option.value = copy.id;
                select.appendChild(option);
            }
            // The closed list cuts long entries off, and the newest copy is chosen: say it where it can be read, too.
            const lost = $('show26-progress-lost');
            lost.textContent = '';
            for (const copy of copies.filter(copy => copy.lostSave))
                lost.appendChild(make('p', 'set-help', progressDate(copy, true) + ': ' + t('show26Progress.lostSave')));
            lost.hidden = !copies.some(copy => copy.lostSave);
            select.dataset.copies = signature;
            select.value = copies.some(copy => copy.id === chosen) ? chosen : info.preferred ?? copies.find(copy => !copy.empty)?.id ?? '';
        }
        $('show26-progress-help').textContent = copies.length ?
            [t('show26Progress.help', { folder: info.folder }), t('show26Progress.onlyBefore')].join(' ') : t('show26Progress.none');
        $('show26-progress-select').hidden = $('show26-progress-folder').hidden = !copies.length;
        const button = $('show26-progress-put-back');
        button.hidden = !copies.length || !info.setUp || !!info.progress;
        button.disabled = !select.value || !!info.blocked || !!state.puttingBack;
    }

    async function askProgress() {
        const info = await run('get-show26-progress');
        if (info?.stays) {
            const text = t('show26Progress.progress');
            status('show26-progress-result', text);
            window.showToast(text, 'info');
        }
        return info;
    }

    async function refreshProgress() {
        state.show26Progress = await askProgress();
        paintProgress();
        return state.show26Progress;
    }

    // Road to the Show tokens (docs/show26.md#show-tokens). The texts are approved word for word.
    const mostTokens = 25000;

    function tokenNumber(value) {
        const locale = window.LauncherI18n.getLanguage();
        return new Intl.NumberFormat(locale === 'es' ? 'es-MX' : locale).format(value); // "25,000", as in the Spanish texts
    }

    function careerDate(saved) {
        const time = new Intl.DateTimeFormat('en-GB', { hour: '2-digit', minute: '2-digit', hourCycle: 'h23' });
        return progressDate({ made: saved }) + ', ' + time.format(new Date(saved * 1000));
    }

    function onShow26Settings() {
        return state.page === 'gameSettings' && cur()?.desc.key === 'show26';
    }

    function takeCareers(info) {
        if (!info) return;
        state.show26Careers = info;
        const tile = state.tiles.show26;
        if (tile && info.read && !info.reading) {
            tile.tokensNotice = info.careers.find(career => career.notice);
            paintTokensNotice(tile);
        }
        paintCareers();
    }

    // An interrupted change: the game may have an older career or none. On the game's page until it is decided. What
    // Undo does is said only when it is offered.
    function interruptedText(career) {
        return [t('show26Tokens.notice'), career.undo === undefined ? '' : t('show26Tokens.noticeUndo', { date: careerDate(career.undo) })]
            .filter(Boolean).join(' ');
    }

    function paintTokensNotice(tile) {
        if (!isCurrent(tile)) return;
        const career = tile.desc.key === 'show26' && !phaseActive(tile) && tile.tokensNotice;
        $('show26-tokens-notice').hidden = !career;
        if (career) $('show26-tokens-notice-text').textContent = interruptedText(career);
        $('show26-tokens-notice-undo').hidden = !career || career.undo === undefined;
        $('show26-tokens-notice-undo').disabled = !!state.changingTokens;
    }

    // For the game's page. Only where tokens were ever changed.
    async function checkCareers() {
        let info = await run('get-show26-careers');
        if (info?.changed && !info.playing && !info.reading) info = await run('get-show26-careers', { refresh: true });
        for (let i = 0; info?.reading && i < 50; i++) {
            await sleep(200);
            info = await run('get-show26-careers');
        }
        // A home read may finish after Settings has started its own refresh.
        if (info?.changed && !onShow26Settings()) takeCareers(info);
    }

    function paintCareers() {
        const info = state.show26Careers;
        // Without the package's own save protection there is only the way back.
        const careers = (info?.careers || []).filter(career => info.offered || career.undo !== undefined || career.notice || career.another || career.held);
        const row = $('show26-tokens-row');
        row.hidden = !onShow26Settings() || !(info?.offered ? info.read || info.playing : careers.length);
        const list = $('show26-tokens-list');
        if (row.hidden) {
            list.textContent = '';
            return;
        }
        // While the game is open nothing is read: the lines from before, or only the reason.
        if (!careers.length) {
            const message = t(info.read ? 'show26Tokens.none' : 'show26Progress.playing');
            if (list.textContent === message) return;
            list.textContent = '';
            list.appendChild(make('p', 'set-help', message));
            return;
        }
        const language = window.LauncherI18n.getLanguage();
        while (list.children.length > careers.length) list.children[careers.length].remove();
        careers.forEach((career, index) => {
            const item = list.children[index] || list.appendChild(make('div'));
            // Keep a pressed button in place when another row or just the file state changes.
            const signature = JSON.stringify([language, info.offered, { ...career, state: undefined }]);
            if (item.dataset.shown === signature) {
                for (const button of item.querySelectorAll('button')) button.disabled = !!state.changingTokens;
                return;
            }
            item.dataset.shown = signature;
            item.textContent = '';
            const line = make('div', 'career-line');
            const text = make('span', '', [career.title, career.saved ? careerDate(career.saved) : '', career.missing ? t('show26Progress.lostSave') :
                career.tokens === undefined ? '' : t('show26Tokens.count', { n: tokenNumber(career.tokens) })].filter(Boolean).join(' · '));
            text.id = 'show26-career-' + index;
            line.appendChild(text);
            const actions = make('div', 'actions');
            const button = (action, callback) => {
                const element = make('button', 'btn btn-secondary', t('show26Tokens.' + action));
                element.type = 'button';
                element.id = `show26-career-${index}-${action}`;
                element.disabled = !!state.changingTokens;
                element.setAttribute('aria-describedby', text.id);
                actions.appendChild(element);
                bind(element.id, 'click', callback);
            };
            line.appendChild(actions);
            item.appendChild(line);
            const current = () => state.show26Careers.careers.find(entry => entry.id === career.id);
            if (career.undo !== undefined) button('undo', () => undoTokens(current()));
            if (info.offered && !career.missing) button('set', () => setTokens(current()));
            const note = [career.another ? t('show26Tokens.another') : career.notice ? interruptedText(career) : '',
                career.held ? t('show26Tokens.held') : ''].filter(Boolean).join(' ');
            if (note) item.appendChild(make('p', 'set-help', note));
        });
    }

    // Until the careers are there: they are read in the background, and not while the game is open.
    async function followCareers() {
        state.careersAgain = true;
        if (state.followingCareers) return;
        state.followingCareers = true;
        try {
            while (onShow26Settings()) {
                const refresh = state.careersAgain;
                state.careersAgain = false;
                let info;
                try {
                    info = await run('get-show26-careers', { refresh });
                    if (!info) break;
                    // A first refresh can return the previous list while the reader is still running.
                    if (!info.reading || state.show26Careers) takeCareers(info);
                } catch (error) { console.error(error); } // asked again
                if (info?.reading) await sleep(200);
                else if (!info || info.asking || info.playing || info.blocked) {
                    await sleep(2000);
                    state.careersAgain = true;
                } else if (!state.careersAgain) break;
            }
        } finally {
            state.followingCareers = false;
        }
    }

    function answerTokens(problem, text) {
        const own = ['damaged', 'unknown', 'another', 'number'];
        // An interrupted "Put it back" was tidied up first. No answer at all: nobody knows whether something was changed.
        const message = !problem ? text : problem === 'put-back' ? t('show26Tokens.interrupted') : problem === 'error' ? t('common.error') : ['playing', 'space'].includes(problem) ? t('show26Progress.' + problem) :
            t('show26Tokens.' + (own.includes(problem) ? problem : 'failed'));
        status('show26-tokens-result', message);
        window.showToast(message, problem ? 'error' : 'success');
    }

    async function changeCareer(career, command, payload, done) {
        if (state.changingTokens) return window.showToast(t('play.busy'), 'error');
        const tile = state.tiles.show26;
        state.changingTokens = true;
        status('show26-tokens-result', '');
        paintCareers();
        paintTokensNotice(tile);
        const ask = async (...request) => {
            try { return await run(...request); } catch (error) { console.error(error); return null; }
        };
        const started = await ask(command, { id: career.id, state: career.state, ...payload });
        let info = await ask('get-show26-careers');
        for (let missing = 0; info ? started !== false && info.busy : missing < 10; missing += !info) {
            await sleep(150);
            info = await ask('get-show26-careers');
        }
        state.changingTokens = false;
        takeCareers(info);
        paintCareers();
        paintTokensNotice(tile);
        const result = started === false ? info?.playing ? 'playing' : 'failed' : started && info ? info.result : 'error';
        // Something was moved and it isn't in order: the notice says so, with the way back.
        if (result !== 'interrupted') answerTokens(result, done);
        const index = (state.show26Careers?.careers || []).findIndex(({ id }) => id === career.id);
        if (index >= 0) $(`show26-career-${index}-set`)?.focus({ preventScroll: true });
        refreshProgress().catch(console.error); // a copy was made before and after
        await (onShow26Settings() ? followCareers() : checkCareers());
    }

    async function setTokens(career) {
        status('show26-tokens-result', ''); // the answer to what was asked before
        if (career.problem) return answerTokens(career.problem);
        if (state.show26Careers?.playing) return answerTokens('playing');
        const tokens = await askTokens();
        if (tokens === null) return;
        await changeCareer(career, 'set-show26-tokens', { tokens: String(tokens) }, t('show26Tokens.saved', { n: tokenNumber(tokens) }));
    }

    function undoQuestion(career) {
        return [t('show26Tokens.undoAsk', { date: careerDate(career.undo) }), career.missing ? '' : t('show26Tokens.aside')].filter(Boolean).join('\n');
    }

    async function undoTokens(career) {
        status('show26-tokens-result', '');
        if (state.show26Careers?.playing) return answerTokens('playing');
        const date = careerDate(career.undo);
        const choice = await window.showMessageBox(t('show26Tokens.undo'), undoQuestion(career),
            [t('show26Tokens.goBack'), { label: t('show26Tokens.cancel'), cancel: true, focus: true }]);
        if (choice === 0) await changeCareer(career, 'undo-show26-tokens', { copy: career.copy }, t('show26Tokens.undone', { date }));
    }

    // Resolves with the number, or null on Cancel.
    function askTokens() {
        const dialog = $('tokens-dialog'), input = $('tokens-number'), opener = document.activeElement;
        input.value = tokenNumber(mostTokens);
        status('tokens-error', '');
        dialog.hidden = false;
        dialog.removeAttribute('inert');
        input.focus();
        input.select?.();
        return new Promise(resolve => {
            const finish = value => {
                $('tokens-save').removeEventListener('click', save);
                $('tokens-cancel').removeEventListener('click', cancel);
                input.removeEventListener('keydown', keys);
                dialog.hidden = true;
                dialog.setAttribute('inert', '');
                if (opener?.isConnected) opener.focus?.();
                resolve(value);
            };
            const save = () => {
                // "25,000", "25.000" and "25 000" as well, but not "2,5".
                const digits = input.value.trim().replace(/[.,\s](?=\d{3}(\D|$))/g, '');
                if (/^\d{1,6}$/.test(digits) && Number(digits) <= mostTokens) return finish(Number(digits));
                status('tokens-error', t('show26Tokens.number'));
                input.focus();
            };
            const cancel = () => finish(null);
            const keys = event => {
                if (event.key !== 'Enter' && event.key !== 'Escape') return;
                event.preventDefault();
                (event.key === 'Enter' ? save : cancel)();
            };
            $('tokens-save').addEventListener('click', save);
            $('tokens-cancel').addEventListener('click', cancel);
            input.addEventListener('keydown', keys);
        });
    }

    // The game makes a new cache at the next start. Asked for after a start that failed because of it, or in Settings.
    async function rebuildGraphicsCache(tile) {
        if (state.rebuildingCache) return;
        state.rebuildingCache = true;
        paintGraphicsCache();
        let info;
        try {
            if (await run('rebuild-show26-cache')) {
                do {
                    await sleep(100);
                    info = await run('get-show26-cache');
                } while (info?.busy);
            }
        } finally {
            state.rebuildingCache = false;
            paintGraphicsCache();
        }
        const problem = !info ? 'playing' : ['none', 'playing', 'failed'].includes(info.result) ? info.result : info.result ? 'failed' : '';
        const text = t('show26Cache.' + (problem || 'done'));
        status('show26-cache-result', text);
        window.showToast(text, problem && problem !== 'none' ? 'error' : 'success');
        // The message about the damaged cache has done its work.
        if (!problem || problem === 'none') {
            tile.play = {};
            if (isCurrent(tile)) renderPlayResult();
        }
        // A page that was opened meanwhile read "busy" and keeps Play disabled until it asks again.
        await gameState(tile);
    }

    function paintGraphicsCache() {
        $('show26-cache-now').disabled = $('show26-cache-rebuild').disabled = !!state.rebuildingCache;
    }

    // True when the copy is in place. The launcher itself refuses while there is progress.
    async function putProgressBack(tile, copy) {
        if (state.puttingBack) return false;
        state.puttingBack = true;
        let info;
        try {
            tile.progressNote = t('show26Progress.working');
            status('show26-progress-result', tile.progressNote);
            paintProgressOffer(tile);
            if (await run('put-back-show26-progress', { id: copy.id })) {
                do {
                    await sleep(250);
                    info = await askProgress();
                } while (info?.busy);
            }
        } finally {
            state.puttingBack = false;
        }
        const known = ['progress', 'playing', 'missing', 'damaged', 'newer', 'space', 'failed'];
        const problem = !info ? 'playing' : known.includes(info.result) ? info.result : info.result || info.message ? 'failed' : '';
        const text = t('show26Progress.' + (problem || 'done'), { date: progressDate(copy), version: copy.version });
        tile.progressNote = problem ? text : '';
        status('show26-progress-result', text);
        window.showToast(text, problem ? 'error' : 'success');
        await refreshProgress();
        await gameState(tile);
        return !problem;
    }

    function offeredProgress(tile) {
        const info = tile.progressInfo;
        return info?.offer && info.copies.find(copy => copy.id === info.offer);
    }

    // After a new Set up on a PC that still has copies. It stays on the game's page until the player answers;
    // "Not now" lasts until the launcher is opened again.
    function paintProgressOffer(tile) {
        if (!isCurrent(tile)) return;
        paintTokensNotice(tile);
        const here = tile.desc.key === 'show26' && !phaseActive(tile);
        // The game brings a newer save back at its next start: an older copy must not get in before it.
        const waits = here && tile.progressInfo?.keeper === 'waits';
        const copy = here && !waits && !tile.progressLater && offeredProgress(tile);
        $('show26-progress-offer').hidden = !copy && !waits;
        $('show26-progress-offer-choice').hidden = !copy;
        if (!copy && !waits) return;
        const text = waits ? t('show26Progress.keeper') : tile.progressNote || t('show26Progress.offer', { date: progressDate(copy) });
        if ($('show26-progress-offer-text').textContent !== text) $('show26-progress-offer-text').textContent = text;
        $('show26-progress-offer-yes').disabled = $('show26-progress-offer-later').disabled = !!state.puttingBack || !!tile.startingPlay;
    }

    async function findProgress(tile) {
        if (tile.desc.key !== 'show26') return;
        tile.progressInfo = tile.game.setUp ? await askProgress() : null;
        paintProgressOffer(tile);
        if (tile.game.setUp) checkCareers().catch(console.error);
        // The package hasn't answered yet whether it brings saves back: ask until it has, less often after a while.
        if (tile.progressInfo?.keeper !== 'asking' || tile.askingKeeper) return;
        tile.askingKeeper = (async () => {
            for (let i = 0; tile.progressInfo?.keeper === 'asking'; i++) {
                await sleep(i < 40 ? 500 : 5000);
                try {
                    tile.progressInfo = await askProgress() || tile.progressInfo;
                } catch (error) { console.error(error); } // asked again
            }
            tile.askingKeeper = null;
            paintProgressOffer(tile);
            if (state.show26Progress) await refreshProgress(); // Settings show the same
        })().catch(console.error);
    }

    // Before a Play: the first one makes new progress, and then it's too late to put the old one back.
    async function settleProgress(tile) {
        if (tile.desc.key !== 'show26' || tile.progressLater) return true;
        await findProgress(tile);
        if (tile.askingKeeper) await Promise.race([tile.askingKeeper, sleep(10000)]);
        const copy = offeredProgress(tile);
        if (!copy) return true;
        const choice = await window.showMessageBox(t('show26Progress.title'),
            [t('show26Progress.offer', { date: progressDate(copy) }), t('show26Progress.onlyBefore')].join(' '),
            [t('show26Progress.putBack'), { label: t('show26Progress.playWithout'), secondary: true }, { label: t('common.cancel'), cancel: true }]);
        return choice === 0 ? putProgressBack(tile, copy) : choice === 1;
    }

    async function followRenderSize() {
        if (state.followingRenderSize || !state.tiles.show26) return;
        state.followingRenderSize = true;
        $('show26-render-row').hidden = false;
        paintRenderSize();
        try {
            while (state.page === 'gameSettings' && cur()?.desc.key === 'show26') {
                // One failed request must not stop the page from following the package.
                if (!state.savingRenderSize) try {
                    const refresh = !!state.refreshRenderSize;
                    state.refreshRenderSize = false;
                    const render = await run('get-show26-render-size', { refresh });
                    if (!state.savingRenderSize && render) {
                        const completed = state.show26Render?.pending && !render.pending;
                        state.show26Render = render;
                        paintRenderSize();
                        if (completed) await gameState(state.tiles.show26);
                    }
                } catch (error) {
                    console.error(error);
                }
                await sleep(400);
            }
        } finally {
            state.followingRenderSize = false;
            state.renderAutoNote = null;
            state.renderAutoDismissed = false;
            state.shadowsFailed = false;
            state.spreadLightingFailed = false;
        }
    }

    function paintSettings() {
        const saved = state.settings;
        paintUnpacker();
        window.IS_OFFLINE = !!saved.offline;
        window.LauncherI18n.setLanguage(saved.language || 'en');
        window.LauncherI18n.applyStaticTranslations();
        paintKeyboardList();
        paintStarLine($('launcher-star'), () => openProject('launcher'), true);
        for (const by of document.querySelectorAll('.nav-outside')) by.textContent = t('outside.by', { author: by.dataset.author });
        if (cur()) paintAboutPort(cur().desc);
        $('language').value = window.LauncherI18n.getLanguage();
        setRadio('channel', saved.channel || 'stable');
        // Each game's "Same as the launcher" row names this channel, and is read again when it changes.
        window.GameChannelView?.launcherChannel(saved.channel);
        setRadio('location', state.location);
        $('switch-mode').disabled = (state.location === 'portable') === !!saved.portable;
        $('offline').checked = !!saved.offlineSaved;
        $('developer-versus').checked = !!saved.developerVersus;
        $('minimize-on-play').checked = saved.minimizeOnPlay === true;
        $('minimize-to-tray').checked = saved.minimizeToTray === true;
        $('developer-versus').disabled = !!saved.testInstance;
        if (state.page === 'gameSettings') {
            $('game-settings-lede').textContent = t('settings.onlyGame', { game: cur().desc.displayName });
            paintRenderSize();
        }
        $('fullscreen').checked = !!saved.fullscreen;
        $('discord-presence').checked = saved.discordPresence !== false;
        $('player-name').value = saved.playerName || '';
        status('player-name-status', replacedNameNotice());
        $('offline-status').hidden = !saved.offline;
        $('check-parts').disabled = !!saved.offline || state.checking;
        window.__setMaximized(state.maximized);
        if (cur()) {
            $('setup-title').textContent = cur().setupView === 'progress' ? $('setup-title').textContent :
                t('setup.title', { game: cur().desc.displayName });
        }
        paintHome();
        paintStartup();
        window.LauncherUpdate.render();
        window.MigrationView?.render();
    }

    async function save(key, value, resultId = 'settings-status') {
        const ok = await run('save-setting', { key, value });
        status(resultId, ok ? '' : t('settings.saveError'));
        state.settings = await run('get-settings') || {};
        paintSettings();
        return ok;
    }

    function getPartStatus(item) {
        const launcher = window.LauncherUpdate.status;
        const own = item.part === 'launcher';
        if (!own && item.bundled) {
            // Where the active runtime came from: the launcher download, a downloaded engine and
            // server update, or the install folder itself (for example set up by show23-pc).
            if (item.source === 'channel')
                return { tone: 'ok', text: t('settings.downloaded'), hint: t('settings.downloadedHint') };
            if (item.source === 'install')
                return { tone: 'ok', text: t('settings.fromInstall'), hint: t('settings.fromInstallHint') };
            return { tone: 'ok', text: t('settings.included'), hint: t('settings.bundledDownload') };
        }
        if (window.IS_OFFLINE) return { text: t('launcherUpdate.offline'), tone: '' };
        const info = own ? launcher : item;
        const noRelease = /^(No release has been published|No release with all its files has been published)/i;
        if (info?.state === 'unpublished' || (own && noRelease.test(info?.error || info?.status || ''))) {
            return { tone: '', text: t('settings.noRelease') };
        }
        switch (info?.state) {
            case 'available':
                return { tone: 'accent', text: t('settings.available', { version: own ? launcher.latest : item.availableVersion }) };
            case 'up-to-date':
                if (!info.fromCache && !info.aheadOfStable && item.version) return { tone: 'ok', text: t('settings.upToDate') };
                break;
            case 'checking':
                return { tone: 'accent', text: t('settings.checking') };
        }
        const text = own ? window.LauncherUpdate.statusLine(launcher) : item.status;
        return { text: text || t('settings.notChecked'), tone: info?.state === 'error' ? 'bad' : '' };
    }

    function paintPartStatus(target, item) {
        const spec = getPartStatus(item);
        target.textContent = '';
        const dot = make('i', 'dot ' + spec.tone);
        dot.setAttribute('aria-hidden', 'true');
        target.appendChild(dot);
        const text = make('span', 'status-text', spec.text);
        if (spec.hint) text.setAttribute('title', spec.hint);
        target.appendChild(text);
    }

    function currentPart(name) {
        return (state.parts.parts || []).find(part => part.part === name) || { part: name };
    }

    function gameVersion(tile) {
        return tile.desc.features.runtimeChannel && !tile.desc.features.versions ? tile.desc.playableVersion || tile.game.version :
            tile.game.version || tile.desc.playableVersion;
    }

    function runtimeVersion(desc, info = {}) {
        if (desc.features.preview) return state.tiles[desc.key]?.game.runtimeVersion || '';
        if (!desc.features.versions) return info.installed || '';
        const versions = [currentPart('emulator').version, currentPart('server').version].filter(Boolean);
        return [...new Set(versions)].join(' / ') || info.installed || '';
    }

    function runtimeSource(desc) {
        if (!desc.features.versions) return { text: '', hint: '' };
        const sources = [currentPart('emulator'), currentPart('server')]
            .filter(part => part.version && part.bundled).map(getPartStatus);
        return {
            text: [...new Set(sources.map(source => source.text))].join(' · '),
            hint: [...new Set(sources.map(source => source.hint))].join(' ')
        };
    }

    function paintHomeVersions() {
        const tile = cur();
        if (!tile) return;
        const { desc, game } = tile;
        const preview = !!desc.features.preview;
        const info = window.GameChannelView?.info(desc.key);
        const version = tile.choosingInstall ? '' : runtimeVersion(desc, info);
        const summary = tileSummary(tile);
        $('scorebug-game').textContent = gameVersion(tile) || t('game.unknown');
        $('scorebug-runtime-label').textContent = t(preview ? 'show26.packageVersion' : 'gameChannel.name');
        $('scorebug-runtime').textContent = version || '—';
        const line = $('scorebug-status');
        line.textContent = '';
        const dot = make('i', 'dot ' + summary.tone);
        dot.setAttribute('aria-hidden', 'true');
        const label = game.runtimeFresh ? t('game.runtimeReady') :
            game.runtimeUnavailable ? t('settings.noVersion') : t(summary.key);
        line.appendChild(dot);
        const source = game.ready ? runtimeSource(desc) : {};
        const text = make('span', '', source.text ? label + ' · ' + source.text : label);
        if (source.hint) text.setAttribute('title', source.hint);
        line.appendChild(text);
    }

    function paintVersions() {
        paintUpdateSummary();
        window.GameChannelView?.render();
    }

    function paintUpdateSummary() {
        const channel = channelText();
        $('footer-channel').textContent = channel;
        $('footer-channel-dot').className = state.settings.channel === 'beta' ? 'dot warn' : 'dot ok';
        $('footer-version').textContent = t('nav.launcherVersion', { version: currentPart('launcher').version || t('game.unknown') });
        const launcher = currentPart('launcher');
        $('launcher-installed-version').textContent = t('settings.launcherVersion') +
            (launcher.version ? ' ' + launcher.version : '');
        paintPartStatus($('part-status-launcher'), launcher);
        // The same update the top bar offers, on the launcher's own row in Settings > Launcher.
        const update = window.LauncherUpdate?.status;
        const updateButton = $('launcher-settings-update');
        if (updateButton) {
            updateButton.hidden = !update?.enabled || !update.canInstall || !!window.IS_OFFLINE ||
                !['available', 'failed'].includes(update.state);
            updateButton.textContent = t('launcherUpdate.update');
        }
        const stamp = Math.max(state.parts.checkedAt || 0, window.LauncherUpdate.status?.checkedAt || 0);
        const checked = stamp ? t('settings.checked', {
            time: new Intl.DateTimeFormat(window.LauncherI18n.getLanguage(), { hour: '2-digit', minute: '2-digit' }).format(stamp)
        }) : '';
        status('parts-checked', checked);
        paintHomeVersions();
    }

    async function refreshParts() {
        state.parts = await run('get-parts') || {};
        paintVersions();
        return state.parts.busy;
    }

    async function followUpdates() {
        if (state.checking) return;
        state.checking = true;
        $('check-parts').disabled = true;
        const refresh = window.LauncherUpdate.follow();
        try {
            for (let attempt = 0; attempt < 95; attempt++) {
                if (!await refreshParts()) break;
                await sleep(500);
            }
            await refresh;
        } finally {
            state.checking = false;
            $('check-parts').disabled = !!state.settings.offline;
            status('update-status', '');
            await refreshParts();
        }
    }

    async function stable() {
        const saved = window.LauncherUpdate.status;
        if (!saved?.aheadOfStable || saved.channel !== 'stable') return;
        if (saved.stableNeedsExtraction) {
            window.LauncherUpdate.openPage();
            return;
        }
        if (!saved.canInstall) return;
        const choice = await window.showMessageBox(
            t('settings.goStable'), t('settings.confirmDowngrade', { current: saved.current, target: saved.latest }),
            [{ label: t('settings.keepBeta'), cancel: true }, t('settings.goStable')]
        );
        if (choice !== 1) {
            await run('keep-beta');
            return;
        }
        if (!await run('request-stable', { version: saved.latest })) {
            status('update-status', t('settings.downgradeFailed'));
            return;
        }
        await followUpdates();
    }

    async function diagnostics() {
        const result = await run('get-support-diagnostics');
        const log = $('diagnostics');
        log.textContent = '';
        if (Array.isArray(result?.sections)) {
            const lines = [];
            for (const { title, channel, rows } of result.sections) {
                if (lines.length) {
                    lines.push('');
                    log.appendChild(make('span', 'log-row', '\u00a0'));
                }
                const heading = channel ? `${title} (${t('updateChannel.' + channel)})` : title;
                lines.push(heading);
                log.appendChild(make('span', 'log-title', heading));
                for (const { label, value, valueKey, argument, argumentKey } of rows) {
                    const labelKey = { originals: 'originals.supportTitle', resolution: 'resolution.label' }[label];
                    const key = t(labelKey || 'support.report.' + label);
                    const detail = valueKey ? t(valueKey, { value: argumentKey ? t(argumentKey) : argument }) : value;
                    const row = make('span', 'log-row');
                    row.appendChild(make('span', 'k', key + ':'));
                    row.appendChild(make('span', '', ' ' + detail));
                    log.appendChild(row);
                    lines.push(key + ': ' + detail);
                }
            }
            state.diagnostics = lines.length ? lines.join('\n') + '\n' : '';
            return;
        }
        state.diagnostics = result?.text || '';
        state.diagnostics.trimEnd().split('\n').forEach((line, index) => {
            const divider = line.indexOf(': ');
            if (index === 0) log.appendChild(make('span', 'log-title', line));
            else if (divider === -1) log.appendChild(make('span', 'log-row', line));
            else {
                const row = make('span', 'log-row');
                row.appendChild(make('span', 'k', line.slice(0, divider + 1)));
                row.appendChild(make('span', '', ' ' + line.slice(divider + 2)));
                log.appendChild(row);
            }
        });
    }

    // ---- Support > Save logs for support ----

    function defaultSupportGame(games) {
        const ready = games.filter(tile => tile.game?.setUp ?? tile.desc.state === 'setUp');
        if (ready.length) return ready.find(tile => tile.desc.key === state.current)?.desc.key || ready[0].desc.key;
        return state.lastSetupGame || state.current;
    }

    function refreshSupportLogs(reset = false, game = '') {
        const select = $('support-logs-game');
        if (!select) return;
        const games = tiles();
        const wanted = game || (!reset && select.value) || defaultSupportGame(games);
        select.textContent = '';
        for (const tile of games) {
            const option = document.createElement('option');
            option.value = tile.desc.key;
            option.textContent = tile.desc.displayName;
            select.appendChild(option);
        }
        if (games.some(tile => tile.desc.key === wanted)) select.value = wanted;
        else if (games.length) select.value = games[0].desc.key;
        paintSupportLogsBusy();
        if (!games.length) status('support-logs-status', t('support.logsNoGames'));
        else if ($('support-logs-status').textContent === t('support.logsNoGames')) status('support-logs-status', '');
    }

    async function openSupport(game = '') {
        showPage('support');
        refreshSupportLogs(true, game);
        await diagnostics();
    }

    async function saveSupportLogs(request) {
        if (state.savingLogs) return;
        const payload = request || { game: $('support-logs-game').value };
        if (!payload.game) return;
        state.savingLogs = true;
        $('support-show-log').hidden = true;
        $('save-logs-plan').hidden = true;
        status('support-logs-status', t('support.savingLogs'));
        paintSupportLogsBusy();
        try {
            const answer = await run('save-support-logs', payload);
            if (answer?.success) {
                state.supportLogPath = answer.path || '';
                const file = answer.name || String(answer.path || '').split(/[\\/]/).pop();
                const folder = answer.folder === 'desktop' ? t('support.desktop') : t('support.downloads');
                status('support-logs-status', t('support.savedLogs', { file, folder }));
                $('support-show-log').hidden = !state.supportLogPath;
            } else {
                status('support-logs-status', supportLogError(answer));
            }
        } catch (error) {
            console.error(error);
            status('support-logs-status', t('support.logsError.generic'));
        } finally {
            state.savingLogs = false;
            paintSupportLogsBusy();
        }
    }

    function supportLogError(answer) {
        const key = 'support.logsError.' + (answer?.code || 'generic');
        const message = t(key);
        return message === key ? t('support.logsError.generic') : message;
    }

    function logBytes(bytes) {
        const value = Number(bytes) || 0;
        if (value < 1024) return `${value} B`;
        if (value < 1024 * 1024) return `${(value / 1024).toFixed(1)} KiB`;
        return `${(value / (1024 * 1024)).toFixed(1)} MiB`;
    }

    function paintSupportLogsBusy() {
        const busy = state.savingLogs || state.planningLogs;
        const none = !state.games.length;
        $('save-logs').disabled = busy || none;
        $('save-logs-review').disabled = busy || none;
        $('save-logs-plan-save').disabled = busy || none;
        $('support-logs-game').disabled = busy || none;
        $('support-graphics-list').hidden = none || $('support-logs-game').value !== 'show26';
        $('support-logs-settings').disabled = busy || none;
        $('save-logs-label').textContent = state.savingLogs ? t('support.savingLogs') : t('support.saveLogsButton');
        $('save-logs-review').textContent = state.planningLogs ? t('support.checkingLogs') : t('support.reviewLogs');
    }

    // What the panel asks for: the plain button sends only { game }.
    function supportLogChoices() {
        const request = { game: $('support-logs-game').value };
        if ($('support-logs-settings').checked) request.settings = true;
        return request;
    }

    function hideSupportLogPlan() {
        $('save-logs-plan').hidden = true;
        $('save-logs-plan-list').textContent = '';
        $('save-logs-plan-total').textContent = '';
    }

    function toggleSupportLogChoices() {
        const panel = $('save-logs-options');
        const open = panel.hidden;
        panel.hidden = !open;
        $('save-logs-choose').setAttribute('aria-expanded', open ? 'true' : 'false');
        if (!open) hideSupportLogPlan();
    }

    async function reviewSupportLogs() {
        if (state.planningLogs || state.savingLogs) return;
        const request = supportLogChoices();
        if (!request.game) return;
        request.plan = true;
        state.planningLogs = true;
        status('support-logs-status', t('support.checkingLogs'));
        paintSupportLogsBusy();
        try {
            const answer = await run('save-support-logs', request);
            if (answer?.success) {
                const list = $('save-logs-plan-list');
                list.textContent = '';
                for (const file of answer.files || []) {
                    const row = make('li', '');
                    row.appendChild(make('span', '', file.name));
                    row.appendChild(make('span', '', logBytes(file.bytes)));
                    list.appendChild(row);
                }
                $('save-logs-plan-total').textContent = t('support.planTotal', { size: logBytes(answer.totalBytes) });
                $('save-logs-plan').hidden = false;
                status('support-logs-status', '');
            } else {
                status('support-logs-status', supportLogError(answer));
            }
        } catch (error) {
            console.error(error);
            status('support-logs-status', t('support.planError'));
        } finally {
            state.planningLogs = false;
            paintSupportLogsBusy();
        }
    }

    function showSupportLog() {
        if (state.supportLogPath) run('open-support-log', { path: state.supportLogPath });
    }

    function gameIsSetUp(tile) {
        return !!(tile.game.setUp || tile.game.ready);
    }

    function mountGameUpdates() {
        const target = state.page === 'gameSettings' ? $('game-settings-updates') :
            state.page === 'setup' ? $('setup-game-updates') : null;
        window.GameChannelView?.mount(cur()?.desc.key, target);
    }

    async function refreshResolution(tile, revision = tile.resolutionRevision) {
        const saved = await run('get-settings', { game: tile.desc.key });
        if (!isCurrent(tile) || state.page !== 'gameSettings' || revision !== tile.resolutionRevision) return;
        const select = $('resolution');
        select.value = Array.from(select.options).some(option => option.value === saved?.resolution)
            ? saved.resolution : '1080p';
        select.disabled = false;
    }

    function hasGraphics(tile) {
        const features = tile.desc.features;
        return gameIsSetUp(tile) && !windowsOnly(tile) && !!(features.preview || features.runtimeChannel || features.versions);
    }

    async function refreshGameGraphics(tile) {
        if (!tile) return;
        const preview = !!tile.desc.features.preview;
        const updates = tile.desc.features.runtimeChannel || tile.desc.features.versions;
        const graphics = hasGraphics(tile);
        $('game-settings-graphics').hidden = !graphics;
        $('game-settings-updates').hidden = !updates || windowsOnly(tile);
        paintCoverSettings(tile);
        $('game-settings-back').textContent = tile.desc.displayName;
        $('game-settings-lede').textContent = t('settings.onlyGame', { game: tile.desc.displayName });
        status('game-settings-status', '');
        $('resolution-row').hidden = preview;
        $('show26-render-row').hidden = !preview;
        $('show26-shadows-row').hidden = true;
        $('show26-spread-lighting-row').hidden = true;
        $('show26-progress-row').hidden = true;
        $('show26-tokens-row').hidden = true;
        $('show26-cache-row').hidden = !preview;
        if (!graphics) return;
        if (preview) {
            state.refreshRenderSize = true;
            state.show26Render = null;
            state.renderAutoNote = null;
            state.renderAutoDismissed = false;
            state.shadowsFailed = false;
            state.spreadLightingFailed = false;
            paintRenderSize();
            status('show26-progress-result', '');
            status('show26-cache-result', '');
            status('show26-tokens-result', '');
            state.show26Careers = null;
            paintCareers();
            refreshProgress().catch(console.error);
            followCareers().catch(console.error);
            await followRenderSize();
        } else {
            $('resolution').disabled = true;
            await refreshResolution(tile);
        }
    }

    async function openGameSettings(opener, updates = false) {
        const tile = cur();
        if (!tile) return;
        const setUp = !updates || gameIsSetUp(tile);
        const page = setUp ? 'gameSettings' : 'setup';
        if (setUp) {
            tile.settingsOpener = opener;
            showPage(page, 'game-settings-back');
        } else if (updates) {
            if (tile.setupBusy || (tile.setupOpener && tile.setupView === 'picker')) {
                tile.setupOpener = opener;
                showPage(page);
                paintSetup();
            } else openSetup('', opener);
        } else return;
        if (state.page !== page) return;
        if (updates) {
            await window.GameChannelView?.ready;
            if (!isCurrent(tile) || state.page !== page) return;
            const panel = $(setUp ? 'game-settings-updates' : 'setup-game-updates');
            panel.scrollIntoView?.({ block: 'start' });
            const channel = $('game-channel-' + tile.desc.key);
            const focus = channel && !channel.disabled ? channel : panel.querySelector('h2');
            focus?.focus({ preventScroll: true });
        }
        await window.GameChannelView?.refresh();
    }

    async function openSettings() {
        showPage('settings');
        // Import from show23-pc: look for show23-pc folders again (one may have been updated or moved since).
        window.MigrationView?.refresh().catch(console.error);
        await Promise.all([window.LauncherUpdate.refresh(), refreshParts(), window.GameChannelView?.refresh()]);
    }

    async function returnHome(button) {
        if (button === 'setup-open' && $(button).hidden) button = 'game-more';
        else if (button && $(button).hidden) button = !$('game-settings-open').hidden ? 'game-settings-open' :
            !$('setup-open').hidden ? 'setup-open' : 'game-more';
        showPage('game', button);
        await gameState(cur());
    }

    function redactProfilePaths(text) {
        // Package diagnostics can quote or escape paths and may use either separator.
        const profilePath = /(?:\\{2,}[?.]\\+)?\b[a-z]:[\\/]+users[\\/]+(?:[^\\/:*?"<>|\r\n]+(?=[\\/])|[^\\/:*?"'<>|\r\n]+(?=["']|$)|[^\s\\/:*?"'<>|)\],;]+)/gim;
        return text.replace(profilePath,
            '%USERPROFILE%');
    }

    async function copy(text, okKey) {
        const answer = await run('copy-to-clipboard', { text });
        window.showToast(t(answer?.success ? okKey : 'support.copyFailed'), answer?.success ? 'success' : 'error');
    }

    function wireSetup() {
        for (const view of ['setup', 'settings']) {
            bind(view + '-unpacker-pick', 'click', async () => {
                const path = await run('browse-file', { title: t('package.program'), filters: [
                    { name: t('package.program'), pattern: '*.exe' }
                ] });
                if (path) await save('unpacker', path);
            });
            bind(view + '-unpacker-clear', 'click', () => save('unpacker', ''));
        }
        bind('cancel-unpack', 'click', async () => {
            const tile = cur();
            tile.cancelRequested = true;
            $('cancel-unpack').disabled = true;
            if (!await run(tile.desc.commands.cancelSetup)) {
                tile.cancelRequested = false;
                if (isCurrent(tile)) $('cancel-unpack').disabled = false;
            }
        });
        bind('remove-game-copy', 'click', async () => {
            const tile = cur();
            if (!tile.desc.features.removeCopy || !tile.game.installedCopy) return;
            setGameMore(false, true);
            const choice = await window.showMessageBox(t('package.remove'), t('package.removeBody'),
                [{ label: t('common.cancel'), cancel: true }, { label: t('package.remove'), danger: true }]);
            if (choice !== 1) return;
            const removed = await run('remove-game-copy');
            await gameState(tile);
            tile.gameStatus = t(removed ? 'package.removed' : 'package.removeFailed');
            if (isCurrent(tile)) status('game-status', tile.gameStatus);
        });
        bind('choose-install', 'click', () => selectInstall('browse'));
        bind('keep-install', 'click', () => selectInstall('keep'));
        bind('use-install', 'click', () => selectInstall('local'));
        bind('setup-open', 'click', () => openSetup());
        bind('originals-recheck', 'click', () => checkOriginals(false));
        bind('originals-folder', 'click', () => checkOriginals(true));
        bind('originals-cancel', 'click', () => run('cancel-show24intl-originals'));
        bind('originals-copy', 'click', async () => {
            const game = cur().game;
            const lines = [t('originals.base', { path: game.baseFolder })];
            for (const key of originalsGroups) {
                const files = (game.originals?.files || []).filter(file => file.group === key);
                if (files.length) lines.push(t('originals.' + key), ...files.map(originalsDescription));
            }
            const reply = await run('copy-to-clipboard', { text: lines.join('\n'), redact: true });
            window.showToast(t(reply?.success ? 'originals.copied' : 'support.copyFailed'), reply?.success ? 'success' : 'error');
        });
        bind('setup-again', 'click', () => openSetup());
        bind('show26-setup-back', 'click', () => returnHome(cur().setupOpener || 'setup-open'));
        bind('show26-setup-start', 'click', () => preparePreview());
        bind('show26-fresh-run', 'change', () => { cur().inputs.freshRun = $('show26-fresh-run').checked; });
        bind('show26-runtime-clear', 'click', () => {
            cur().inputs.runtime = '';
            paintPreviewSetup(cur());
            $('show26-runtime-pick').focus();
        });
        for (const field of ['dump', 'runtime']) {
            bind('show26-' + field + '-pick', 'click', async () => {
                const path = await run('browse-folder');
                if (path) usePreviewPath(field, path);
            });
        }
        for (const event of ['change', 'keydown']) {
            bind('show26-dump-path', event, e => {
                if (event === 'keydown' && e.key !== 'Enter') return;
                if (event === 'keydown') e.preventDefault();
                commitPreviewPath('dump');
            });
        }
        bind('setup-back', 'click', () => returnHome(cur().setupOpener || 'setup-open'));
        bind('setup-cancel', 'click', () => returnHome(cur().setupOpener || 'setup-open'));
        bind('setup-edit', 'click', () => cur().desc.features.preview ? paintPreviewSetup(cur(), true) : showPicker('base-choose'));
        bind('show26-cache-now', 'click', () => rebuildGraphicsCache(cur()));
        bind('show26-cache-rebuild', 'click', () => rebuildGraphicsCache(cur()));
        bind('show26-progress-folder', 'click', async () => {
            if (!await run('open-show26-progress')) window.showToast(t('startOver.folderUnavailable'), 'error');
        });
        bind('show26-progress-offer-yes', 'click', async () => {
            const tile = cur();
            const copy = offeredProgress(tile);
            if (copy) await putProgressBack(tile, copy);
        });
        // Another launcher or the game can have changed them meanwhile.
        window.addEventListener('focus', () => {
            if (onShow26Settings()) followCareers().catch(console.error);
            else if (cur()?.desc.key === 'show26' && cur().game?.setUp) checkCareers().catch(console.error);
        });
        bind('show26-tokens-notice-undo', 'click', () => undoTokens(cur().tokensNotice));
        bind('show26-progress-offer-later', 'click', () => {
            cur().progressLater = true;
            paintProgressOffer(cur());
            $('play').focus({ preventScroll: true });
        });
        bind('show26-progress-copy', 'change', () => {
            const select = $('show26-progress-copy');
            select.dataset.chosen = select.value;
            paintProgress();
        });
        bind('show26-progress-put-back', 'click', async () => {
            const copy = state.show26Progress?.copies.find(entry => entry.id === $('show26-progress-copy').value);
            if (copy) await putProgressBack(cur(), copy);
        });
        bind('setup-done', 'click', () => returnHome('setup-open'));
        bind('setup-save-logs', 'click', () => openSupport(cur().desc.key));
        bind('setup-retry', 'click', () => cur().desc.features.preview ? preparePreview() : submitSetup());
        bind('setup-continue', 'click', submitSetup);
        bind('copy-setup', 'click', () => copy(cur().setupDetails, 'setup.detailsCopied'));

        for (const kind of ['package', 'folder']) {
            bind('base-' + kind, 'click', () => {
                const tile = cur();
                if (kind === 'package' && tile.desc.features.setupPackages === false) return;
                if (tile.sourceKind !== kind) setInput('base', '');
                tile.sourceKind = kind;
                setRadio('base-kind', kind);
                setupInputsChanged();
            });
        }
        bind('base-show24', 'click', () => show24Base(cur(), true));
        bind('base-choose', 'click', async () => {
            const tile = cur();
            const path = tile.sourceKind === 'package' ? await pickPackage('setup.package') : await run('browse-folder');
            if (path && isCurrent(tile)) setInput('base', path);
            setupInputsChanged();
        });
        bind('update-package', 'click', async () => {
            const tile = cur();
            if (tile.desc.features.setupPackages === false) return;
            const path = await pickPackage('setup.pickUpdate');
            if (path && isCurrent(tile)) setInput('update', path);
            setupInputsChanged();
        });
        bind('update-folder', 'click', async () => {
            const tile = cur();
            const path = await run('browse-folder');
            if (path && isCurrent(tile)) setInput('update', path);
            setupInputsChanged();
        });
        bind('update-clear', 'click', () => {
            setInput('update', '');
            setupInputsChanged();
        });
        bind('install-folder', 'click', async () => {
            const tile = cur();
            const path = await run('browse-folder');
            if (path && isCurrent(tile)) setInput('install', path);
            setupInputsChanged();
        });
    }

    // A PSN online ID starts with an ASCII letter. The game shows a space as X.
    function nameProblem(name, complete = true) {
        if (name && !/^[A-Za-z]/.test(name)) return 'playerName.rules';
        if (name.includes(' ')) return 'playerName.noSpaces';
        if (/[^A-Za-z0-9_-]/.test(name)) return 'playerName.rules';
        return complete && (name.length < 3 || name.length > 16) ? 'playerName.rules' : '';
    }

    function validatedName(input, feedback) {
        const name = input.value.replace(/^ +| +$/g, '');
        const problem = nameProblem(name);
        status(feedback, problem ? t(problem) : '');
        if (problem) input.focus();
        return problem ? '' : name;
    }

    // While typing: say at once why a space or another character will not do (length is checked on save).
    function checkNameWhileTyping(input, feedback) {
        const problem = nameProblem(input.value.replace(/^ +| +$/g, ''), false);
        status(feedback, problem ? t(problem) : '');
    }

    function replacedNameNotice() {
        const replaced = state.settings?.playerNameReplaced;
        return replaced && state.settings.playerName ?
            t('playerName.replaced', { old: replaced, name: state.settings.playerName }) : '';
    }

    async function persistPlayerName(name) {
        try {
            if (await run('save-setting', { key: 'playerName', value: name })) {
                state.settings.playerName = name;
                state.settings.playerNameReplaced = '';
                $('player-name').value = name;
                return true;
            }
        } catch (error) {
            console.error(error);
        }
        return false;
    }

    async function promptForPlayerName() {
        let suggestion;
        try { suggestion = await run('suggest-player-name'); }
        catch (error) { console.error(error); }
        suggestion = suggestion || 'Player';
        const dialog = $('player-name-dialog');
        const input = $('first-player-name');
        input.value = suggestion;
        status('first-player-name-error', '');
        dialog.hidden = false;
        dialog.removeAttribute('inert');
        input.focus();
        return new Promise(resolve => {
            state.finishNamePrompt = useSuggestion => {
                const name = useSuggestion ? suggestion : validatedName(input, 'first-player-name-error');
                if (!name) return;
                state.finishNamePrompt = null;
                dialog.hidden = true;
                dialog.setAttribute('inert', '');
                resolve(name);
            };
        });
    }

    function wireSettings() {
        bind('show26-render-size', 'change', async () => {
            const select = $('show26-render-size');
            if (select.disabled || Array.from(select.options).find(option => option.value === select.value)?.disabled) return;
            const value = select.value;
            state.savingRenderSize = true;
            state.renderAutoNote = null;
            state.renderAutoDismissed = true;
            paintRenderSize();
            try {
                state.show26Render = await run('set-show26-render-size', { value }) || state.show26Render;
                if (state.tiles.show26) await gameState(state.tiles.show26);
            } finally {
                state.savingRenderSize = false;
                paintRenderSize();
            }
        });
        for (const choice of ['auto', 'on', 'off']) {
            bind('show26-shadows-choice-' + choice, 'click', async () => {
                if (state.savingShadows || choice === (state.show26Render?.shadows?.value || 'auto')) return;
                state.savingShadows = choice;
                state.shadowsFailed = false;
                paintShadows();
                try {
                    const saved = await run('set-show26-shadows', { value: choice });
                    state.shadowsFailed = !saved?.accepted;
                    if (saved?.shadows) state.show26Render = saved;
                } catch (error) {
                    state.shadowsFailed = true;
                    throw error;
                } finally {
                    state.savingShadows = '';
                    paintShadows();
                }
            });
        }
        for (const choice of ['on', 'off']) {
            bind('show26-spread-lighting-choice-' + choice, 'click', async () => {
                const lighting = state.show26Render?.spreadLighting;
                const current = lighting?.value === 'on' ? 'on' : 'off';
                if (lighting?.offered !== true || state.savingSpreadLighting || choice === current) return;
                state.savingSpreadLighting = choice;
                state.spreadLightingFailed = false;
                paintSpreadLighting();
                try {
                    const saved = await run('set-show26-spread-lighting', { value: choice });
                    state.spreadLightingFailed = !saved?.accepted;
                    if (saved?.spreadLighting) state.show26Render.spreadLighting = saved.spreadLighting;
                } catch (error) {
                    state.spreadLightingFailed = true;
                    throw error;
                } finally {
                    state.savingSpreadLighting = '';
                    paintSpreadLighting();
                }
            });
        }
        for (const channel of ['stable', 'beta']) {
            bind('channel-' + channel, 'click', async () => {
                if (state.savingChannel || channel === state.settings.channel ||
                    window.LauncherUpdate.status?.channelChangeAllowed === false) return;
                state.savingChannel = true;
                try {
                    if (await save('channel', channel)) {
                        // The backend invalidates the old selection and begins the new launcher check.
                        await followUpdates();
                    }
                } finally {
                    state.savingChannel = false;
                }
            });
        }
        for (const location of ['installed', 'portable']) {
            bind('location-' + location, 'click', () => {
                state.location = location;
                setRadio('location', location);
                $('switch-mode').disabled = (location === 'portable') === !!state.settings.portable;
            });
        }
        bind('language', 'change', async () => {
            await save('language', $('language').value);
            paintVersions();
        });
        bind('check-parts', 'click', async () => {
            if (!await run('check-parts')) return;
            status('update-status', t('settings.checking'));
            await followUpdates();
        });
        bind('switch-stable', 'click', stable);
        // Import from show23-pc finished: its settings and install are this launcher's now.
        document.addEventListener('show23-imported', async () => {
            try {
                state.settings = await run('get-settings') || {};
                paintSettings();
                await loadGames();
                await Promise.all([...tiles().map(tile => gameState(tile)), refreshParts()]);
            } catch (error) { console.error(error); }
        });
        // A downloaded runtime set: the tile's status can now offer Update engine and server.
        document.addEventListener('game-runtime-ready', event => {
            const tile = state.tiles[event.detail?.game];
            if (tile) gameState(tile);
        });
        document.addEventListener('show26-package-setup', async ({ detail }) => {
            if (!state.tiles.show26) return;
            if (state.current === 'show26' && state.page === 'setup') {
                openSetup(detail.version, cur().setupOpener);
                return;
            }
            await selectGame('show26');
            if (state.current === 'show26') openSetup(detail.version);
        });
        bind('save-player-name', 'click', async () => {
            const name = validatedName($('player-name'), 'player-name-status');
            if (!name) return;
            $('save-player-name').disabled = true;
            try {
                const saved = await persistPlayerName(name);
                status('player-name-status', t(saved ? 'playerName.saved' : 'settings.saveError'));
                if (saved && cur()) renderPlayResult();
            } finally { $('save-player-name').disabled = false; }
        });
        bind('resolution', 'change', async () => {
            const tile = cur();
            if (state.page !== 'gameSettings' || !tile || tile.desc.features.preview) return;
            const select = $('resolution');
            const revision = tile.resolutionRevision = (tile.resolutionRevision || 0) + 1;
            select.disabled = true;
            try {
                const saved = await run('save-setting', { game: tile.desc.key, key: 'resolution', value: select.value });
                if (isCurrent(tile) && state.page === 'gameSettings')
                    status('game-settings-status', saved ? '' : t('settings.saveError'));
                await refreshResolution(tile, revision);
            } finally {
                if (isCurrent(tile) && state.page === 'gameSettings' && revision === tile.resolutionRevision)
                    select.disabled = false;
            }
        });
        bind('fullscreen', 'change', () => save('fullscreen', String($('fullscreen').checked)));
        bind('discord-presence', 'change', () => save('discordPresence', String($('discord-presence').checked)));
        bind('minimize-on-play', 'change', () => save('minimizeOnPlay', String($('minimize-on-play').checked)));
        bind('minimize-to-tray', 'change', () => save('minimizeToTray', String($('minimize-to-tray').checked)));
        bind('discord-presence-notice-dismiss', 'click', async () => {
            state.presenceNotice = false;
            if (state.settings) state.settings.discordPresenceNotice = false;
            paintHome();
            await run('save-setting', { key: 'discordPresenceNotice', value: 'dismissed' });
        });
        bind('administrator-notice-dismiss', 'click', () => {
            // Hidden for this run only: the next start as administrator says it again.
            state.administratorNoticeDismissed = true;
            paintHome();
        });
        bind('unlock-all-cards', 'change', async () => {
            const toggle = $('unlock-all-cards');
            const tile = cur();
            tile.savingUnlockAllCards = true;
            toggle.disabled = true;
            try {
                tile.unlockSaveFailed = !await run('save-setting', {
                    key: 'unlockAllCards', value: String(toggle.checked), game: tile.desc.key
                });
                await refreshUnlock(tile);
            }
            finally {
                tile.savingUnlockAllCards = false;
                paintHome();
            }
        });
        bind('online-play', 'change', async () => {
            const toggle = $('online-play');
            const tile = cur();
            const enabled = toggle.checked;
            tile.savingOnline = true;
            toggle.disabled = true;
            try {
                tile.onlineSaveFailed = await run(`set-${tile.desc.key}-online`, { enabled }) !== true;
                if (!tile.onlineSaveFailed && tile.game.online) tile.game.online = { ...tile.game.online, enabled };
            } finally {
                tile.savingOnline = false;
                paintHome();
            }
        });
        bind('online-name', 'input', () => checkNameWhileTyping($('online-name'), 'online-name-status'));
        bind('save-online-name', 'click', async () => {
            const name = validatedName($('online-name'), 'online-name-status');
            if (!name) return;
            $('save-online-name').disabled = true;
            try {
                const saved = await persistPlayerName(name);
                status('online-name-status', t(saved ? 'playerName.saved' : 'settings.saveError'));
                paintHome();
            } finally { $('save-online-name').disabled = false; }
        });
        bind('offline', 'change', async () => {
            const enable = $('offline').checked;
            if (!await save('offline', String(enable)) || enable === !!state.settings.offline) return;
            if (enable) {
                const choice = await window.showMessageBox(t('settings.offline'), t('settings.restartOfflineBody'),
                    [{ label: t('common.cancel'), cancel: true }, t('settings.restart')]);
                if (choice === 1) await run('relaunch');
            }
        });
        bind('developer-versus', 'change', async () => {
            await save('developerVersus', String($('developer-versus').checked));
            // The tiles' features follow the setting: the Head-to-head button appears or goes.
            await loadGames();
        });
        bind('restart-online', 'click', () => run('relaunch-online'));
        bind('use-this-copy', 'click', async () => {
            const button = $('use-this-copy');
            button.disabled = true;
            try {
                const result = await run('use-this-copy');
                const message = result?.desktop && result.startMenu ? 'updated' :
                    result?.desktop ? 'desktopOnly' : result?.startMenu ? 'startMenuOnly' : 'failed';
                window.showToast(t('shortcuts.' + message), message === 'updated' ? 'success' : 'error');
            } finally { button.disabled = false; }
        });
        bind('switch-mode', 'click', async () => {
            const answer = await run('switch-portable', { portable: state.location === 'portable' });
            if (!answer?.success) status('settings-status', t(answer?.error === 'no-room' ? 'show26Progress.space' : 'settings.saveError'));
        });
    }

    // ---- game updates (docs/game-channel.md#update-notice) ----

    const offlineNow = () => !!(state.settings.offline || state.settings.offlineSaved || window.IS_OFFLINE);
    const PLAY_CHECK_WAIT_MS = 5000;

    // The update a tile offers: the last check of its channel (get-game-channel's update) against what
    // this PC has now. None offline, while the game runs, or before its runtime can be played (Set up and
    // the first download have their own panel).
    function gameUpdate(tile) {
        const info = window.GameChannelView?.info(tile.desc.key);
        const notice = info?.update;
        const game = tile.game;
        if (tile.choosingInstall || !notice?.kind || !notice.version || offlineNow() || !game.ready || phaseActive(tile) ||
            (game.runtimeInUse && !game.cardImporting && !tile.cards.busy)) return null;
        // Update engine and server switches to the runtime the runtime check offers.
        const installed = runtimeVersion(tile.desc, info);
        if (notice.kind === 'ready' && !tile.desc.features.preview)
            return game.runtimeUpdateVersion && game.runtimeUpdateVersion !== installed ?
                { kind: 'ready', version: game.runtimeUpdateVersion, size: 0, launcher: '' } : null;
        if (notice.version === installed) return null;
        if (!['available', 'ready', 'needsLauncher'].includes(notice.kind)) return null;
        return { kind: notice.kind, version: notice.version, size: notice.size || 0, launcher: notice.minLauncher || '' };
    }

    function updateSize(bytes) {
        const gb = (bytes || 0) / (1024 ** 3);
        return gb >= 1 ? t('show26.gb', { size: gb.toFixed(1) }) : window.GameChannelView.size(bytes);
    }

    function paintUpdateBadge() {
        const tile = cur();
        const badge = $('game-update-badge');
        if (!tile || !badge) return;
        const update = gameUpdate(tile);
        badge.hidden = !update;
        badge.className = 'pill ' + (update?.kind === 'needsLauncher' ? 'warn' : 'accent');
        const text = !update ? '' : update.kind === 'needsLauncher' ? t('gameUpdate.badgeLauncher') :
            t('gameUpdate.badge') + ' · ' + update.version;
        if ($('game-update-badge-text').textContent !== text) $('game-update-badge-text').textContent = text;
        if (update) badge.setAttribute('title', tile.desc.displayName + ' ' + update.version);
        else badge.removeAttribute('title');
        const info = window.GameChannelView?.info(tile.desc.key);
        const button = $('game-update-check');
        $('game-update-controls').hidden = !(info || tile.checkingUpdate) || !(tile.game.setUp || tile.game.ready);
        const checking = tile.checkingUpdate || info?.phase === 'checking';
        button.disabled = !tile.game.ready || offlineNow() || phaseActive(tile) || !!tile.game.runtimeInUse ||
            tile.startingPlay || !!tile.gameUpdate || !!info?.busy || !!info?.blocked || checking;
        button.textContent = t(checking ? 'gameCheck.checking' : 'gameCheck.action');
        const note = $('game-update-status');
        const result = tile.updateStatus && !update && !checking && !offlineNow() && !phaseActive(tile) ?
            t(tile.updateStatus) : '';
        if (note.textContent !== result) note.textContent = result;
        note.hidden = !result;
        paintUpdateBar();
    }

    async function checkHomeUpdates() {
        const tile = cur();
        if ($('game-update-check').disabled) return;
        tile.checkingUpdate = true;
        tile.updateStatus = '';
        paintUpdateBadge();
        try {
            const info = await window.GameChannelView.checkGameQuiet(tile.desc.key, 'home');
            if (info && !gameUpdate(tile))
                tile.updateStatus = info.checkFailed ? 'gameCheck.unavailable' : 'gameCheck.current';
        } catch (_) {
            tile.updateStatus = 'gameCheck.unavailable';
        } finally {
            tile.checkingUpdate = false;
            if (isCurrent(tile)) paintUpdateBadge();
        }
        if (tile.updateStatus) {
            const result = tile.updateStatus;
            setTimeout(() => {
                if (tile.updateStatus !== result || tile.checkingUpdate) return;
                tile.updateStatus = '';
                if (isCurrent(tile)) paintUpdateBadge();
            }, 5000);
        }
    }

    // The bar above every page while Update and play runs, then its closing message until dismissed.
    function paintUpdateBar() {
        const bar = $('game-update-bar');
        if (!bar) return;
        const owner = tiles().find(tile => tile.gameUpdate);
        const work = owner?.gameUpdate;
        const closing = !work && state.updateBar;
        bar.hidden = !work && !closing;
        if (bar.hidden) return;
        let text = closing ? closing.text : '';
        let percent;
        // Show 26 unpacks and prepares. Without a percent (older packages) the bar only moves.
        const step = work?.info?.work && ['downloading', 'installing'].includes(work.stage) ?
            window.LauncherI18n.show26Work(work.info.work) : null;
        if (step) ({ text, percent } = step);
        else if (work) {
            const values = { game: owner.desc.displayName, version: work.version };
            if (work.stage === 'downloading') {
                const info = work.info || {};
                percent = info.total ? Math.min(100, Math.floor(100 * (info.done || 0) / info.total)) : 0;
                text = window.LauncherI18n.downloadProgress(t('gameUpdate.downloading', { ...values, percent }), info);
            } else text = t('gameUpdate.' + work.stage, values);
        }
        if ($('game-update-text').textContent !== text) $('game-update-text').textContent = text;
        $('game-update-icon').setAttribute('href', closing ? '#icon-info' : '#icon-download');
        const moving = !!step && percent === undefined;
        const progress = $('game-update-progress');
        progress.hidden = percent === undefined && !moving;
        if (moving) {
            progress.setAttribute('aria-busy', 'true');
            progress.removeAttribute('aria-valuenow');
        } else {
            progress.removeAttribute('aria-busy');
            progress.setAttribute('aria-valuenow', String(percent || 0));
        }
        $('game-update-fill').style.width = moving ? '' : (percent || 0) + '%';
        const cancel = $('game-update-cancel');
        cancel.hidden = !work || !['checking', 'downloading'].includes(work.stage);
        cancel.disabled = !!work?.cancel;
        $('game-update-dismiss').hidden = !closing;
    }

    // Update and play: download (when not downloaded yet), switch to the new runtime the way Update
    // engine and server does (it keeps the previous one), check it, then the caller plays. Nothing is
    // switched before the download finished; a failed switch keeps the previous runtime active.
    async function runUpdate(tile, update) {
        const view = window.GameChannelView;
        const key = tile.desc.key;
        const preview = !!tile.desc.features.preview;
        const work = tile.gameUpdate = { stage: 'checking', version: update.version, cancel: false, info: null };
        const fail = reason => ({ result: 'failed', reason });
        const follow = () => view.followGame(key, info => {
            work.info = info;
            paintUpdateBar();
        });
        state.updateBar = null;
        paintHome();
        try {
            if (update.kind === 'available') {
                let info = await follow();
                if (info.phase !== 'available' || info.latest !== update.version) {
                    // The notice came from an earlier start: ask the feed for the release to download.
                    if (!await run('check-game-channel', { game: key })) return fail(t('gameUpdate.reasonBusy'));
                    info = await follow();
                    if (work.cancel) return { result: 'cancelled' };
                    if (info.needsLauncher) return fail(t('gameUpdate.reasonLauncher', { launcher: info.needsLauncher }));
                    if (info.checkFailed) return fail(t('gameCheck.unavailable'));
                    if (info.phase !== 'available' && info.phase !== 'ready')
                        return fail(info.error || t('gameCheck.unavailable'));
                }
                if (info.phase === 'available') {
                    work.version = info.latest;
                    work.stage = 'downloading';
                    paintUpdateBar();
                    if (work.cancel) return { result: 'cancelled' };
                    if (!await run('download-game-channel', { game: key, version: info.latest })) return fail(t('gameUpdate.reasonBusy'));
                    info = await follow();
                    if (work.cancel || info.canceled) return { result: 'cancelled' };
                    if (info.phase !== 'ready')
                        return fail(info.error === 'install-failed' ? t('gameChannel.installFailed') : info.error || t('gameUpdate.reasonUnknown'));
                }
            }
            if (work.cancel) return { result: 'cancelled' };
            work.stage = 'installing';
            paintHome();
            if (preview) {
                const info = await view.followGame(key);
                // A downloaded set can be applied even when the last check failed (the phase then says error):
                // the notice still names it, and update-show26-package accepts only a downloaded newer set.
                const target = info.phase === 'ready' ? info.latest :
                    info.multipart && info.update?.kind === 'ready' && info.update.version === info.bundled ? info.bundled : '';
                if (!target) return fail(t('gameUpdate.reasonApply'));
                work.version = target;
                paintUpdateBar();
                if (!await run('update-show26-package', { version: target })) return fail(t('gameUpdate.reasonBusy'));
                const after = await follow();
                if (after.phase === 'error' || after.error)
                    return fail(window.LauncherI18n.show26SetupError(after) || after.error || t('gameUpdate.reasonUnknown'));
                await gameState(tile);
                if (!tile.game.ready) return fail(t('gameUpdate.reasonUnknown'));
            } else {
                // The runtime check names the downloaded runtime once it has looked at it (gameState waits
                // while it checks); a status read just before that check began is asked again a few times.
                let target = '';
                const deadline = Date.now() + 120000;
                for (let quiet = 0; !target && quiet < 8 && Date.now() < deadline;) {
                    await gameState(tile);
                    target = tile.game.runtimeUpdateVersion || '';
                    if (!target && !tile.game.checkingRuntime) {
                        quiet++;
                        await sleep(250);
                    }
                }
                if (!target) return fail(t('gameUpdate.reasonApply'));
                work.version = target;
                paintUpdateBar();
                const commands = tile.desc.commands;
                if (!await run(commands.changeRuntime, { operation: 'update', version: target })) return fail(t('gameUpdate.reasonInUse'));
                let result;
                for (;;) {
                    result = await run(commands.runtimeStatus);
                    if (!result?.busy) break;
                    await sleep(250);
                }
                if (!result?.success)
                    return fail(result?.error === 'in-use' ? t('gameUpdate.reasonInUse') : result?.error || t('gameUpdate.reasonUnknown'));
                // Play starts only on a runtime the check passes. One that does not is undone: Restore
                // selects the runtime it replaced (runtimeUndoVersion), which the update kept.
                await gameState(tile);
                if (!tile.game.ready) {
                    const reason = tile.game.runtimeError || t('gameUpdate.reasonUnknown');
                    const previous = tile.game.runtimeUndoVersion || '';
                    if (previous) {
                        work.stage = 'restoring';
                        paintUpdateBar();
                        if (await run(commands.changeRuntime, { operation: 'rollback', version: previous })) {
                            let undone;
                            for (;;) {
                                undone = await run(commands.runtimeStatus);
                                if (!undone?.busy) break;
                                await sleep(250);
                            }
                            await gameState(tile);
                            await refreshParts();
                            await view.followGame(key);
                            if (undone?.success && tile.game.ready) return { result: 'undone', reason, version: target, previous };
                        }
                    }
                    await refreshParts();
                    return { result: 'broken', reason, version: target };
                }
                await refreshParts();
            }
            await view.followGame(key);
            work.stage = 'starting';
            paintUpdateBar();
            return { result: 'done' };
        } catch (error) {
            console.error(error);
            return fail(t('gameUpdate.reasonUnknown'));
        }
    }

    async function updateLauncher() {
        const launcher = window.LauncherUpdate;
        const offered = () => ['available', 'failed', 'ready'].includes(launcher.status?.state);
        if (!offered()) await launcher.check();
        if (offered()) await launcher.act();
        else launcher.openPage();
    }

    // Play, Host and Join ask first when the tile offers an update. 'play': play now (updated or not);
    // '': the player closed the prompt or cancelled the update.
    async function offerUpdate(tile, checkOnPlay = true) {
        // No prompt during Set up, Verify, the runtime check or a card download, nor while a download runs.
        if (!tile.game.ready || offlineNow() || tile.setupBusy || tile.verifying || tile.game.checkingRuntime ||
            tile.cards.busy || tile.startingCards || tiles().some(owner => owner.gameUpdate)) return 'play';
        const view = window.GameChannelView;
        const key = tile.desc.key;
        let info = view?.info(key);
        // 'cleaning': Show 26 tidies up old packages for a moment after the launcher opens.
        if (checkOnPlay && view && (!info?.busy || ['checking', 'cleaning'].includes(info.phase))) {
            let timer, over = false;
            tile.checkingUpdate = true; // the page says "Checking…" while Play waits
            if (isCurrent(tile)) paintUpdateBadge();
            try {
                const check = info?.phase === 'checking' ? view.followGame(key) : view.checkForPlay(key, () => over);
                const deadline = new Promise(resolve => { timer = setTimeout(resolve, PLAY_CHECK_WAIT_MS); });
                await Promise.race([check, deadline]);
            } catch (_) {
                // The tile can still offer the last known update when a check fails.
            } finally {
                over = true;
                clearTimeout(timer);
                tile.checkingUpdate = false;
                if (isCurrent(tile)) paintUpdateBadge();
            }
            info = view.info(key);
        }
        let update = gameUpdate(tile);
        if (!update || (info?.busy && info.phase !== 'checking')) return 'play';
        const game = tile.desc.displayName;
        const title = t('gameUpdate.title');
        const cancel = { label: t('common.cancel'), cancel: true };
        const installed = runtimeVersion(tile.desc, info);
        const values = { game, installed, new: update.version, version: update.version, launcher: update.launcher };
        const message = (key, extra) => t('gameUpdate.' + key + (installed ? 'Installed' : ''), { ...values, ...extra });
        // After Restore, start on the button for the installed version.
        const playThis = { label: message('playThis'), secondary: true, focus: !!info?.update?.declined };
        if (update.kind === 'needsLauncher') {
            const choice = await window.showMessageBox(title, message('bodyLauncher'),
                [t('gameUpdate.updateLauncher'), playThis, cancel]);
            if (choice === 0) await updateLauncher();
            return choice === 1 ? 'play' : '';
        }
        const body = update.kind === 'ready' || !update.size ? message('bodyReady') :
            [message('body', { size: t('gameUpdate.size', { size: updateSize(update.size) }) }),
                tile.desc.features.preview ? t('gameUpdate.large') : ''].filter(Boolean).join(' ');
        const choice = await window.showMessageBox(title, body, [t('gameUpdate.updateAndPlay'), playThis, cancel]);
        if (choice === 1) return 'play';
        if (choice !== 0) return '';
        for (;;) {
            const outcome = await runUpdate(tile, update);
            if (outcome.result === 'done') return 'play';
            tile.gameUpdate = null;
            if (outcome.result === 'cancelled') {
                state.updateBar = { text: t('gameUpdate.cancelled') };
                paintHome();
                return '';
            }
            paintHome();
            const reason = String(outcome.reason || t('gameUpdate.reasonUnknown')).trim().replace(/[.。]+$/, '');
            const current = runtimeVersion(tile.desc, view?.info(key));
            const playCurrent = current ? t('gameUpdate.playThisInstalled', { installed: current }) : t('gameUpdate.playThis');
            if (outcome.result === 'undone') {
                const next = await window.showMessageBox(title, t('gameUpdate.undone',
                    { game, version: outcome.version, previous: outcome.previous, reason }),
                    [{ label: playCurrent, focus: true }, cancel]);
                return next === 0 ? 'play' : '';
            }
            if (outcome.result === 'broken') {
                await window.showMessageBox(title, t('gameUpdate.broken', { game, version: outcome.version, reason }),
                    [{ label: t('common.ok'), cancel: true }]);
                return '';
            }
            const next = await window.showMessageBox(title, t('gameUpdate.failed', { reason }),
                [playCurrent, { label: t('gameUpdate.tryAgain'), secondary: true }, cancel]);
            if (next !== 1) return next === 0 ? 'play' : '';
            update = gameUpdate(tile) || update;
        }
    }

    // Friend Match: Host and Join ask the same way, because both players need the same version.
    async function beforeVersus(key) {
        const tile = state.tiles[key];
        if (!tile) return true;
        if (tile.startingPlay || tile.choosingInstall) return false;
        tile.startingPlay = true;
        paintHome();
        try {
            return await offerUpdate(tile) === 'play';
        } finally {
            tile.startingPlay = false;
            tile.gameUpdate = null;
            paintHome();
            // Restart now (a launcher update started from the prompt) waits for Play to settle.
            window.LauncherUpdate?.render();
        }
    }

    // After the launcher's own check: each set-up game's channel, one after another. The backend asks
    // the feed only when its last result is missing or three hours old.
    async function checkGameUpdates() {
        const view = window.GameChannelView;
        if (!view || offlineNow()) return;
        await view.ready;
        for (const tile of tiles()) {
            if (offlineNow() || !view.info(tile.desc.key)) continue;
            // The tile's status as it is now (read at start, it may predate the runtime check).
            try {
                await gameState(tile);
                if (tile.game.ready && !offlineNow() && !phaseActive(tile) && !tile.startingPlay)
                    await view.backgroundCheck(tile.desc.key);
                await gameState(tile);
            } catch (error) { console.error(error); }
        }
        paintHome();
    }

    // ---- play ----

    function editionRefusalLine(tile) {
        return tile.desc.key === 'show24intl' && tile.play.result === 'engineExit'
            ? tile.play.log?.split(/[\r\n]+/).find(line => line.startsWith('ERROR: International Classic')) : '';
    }

    function editionMenuFile(line) {
        return line?.match(/\b(?:FRONTEND\.PS4|FRONTEND\.LANG_EN|HELP-FE\.PS4_EN|DYNAMICLOADINGSCREENS\.LANG_EN|PRESOSDS[12]\.PS4)\b/i)?.[0];
    }

    function renderPlayResult() {
        const tile = cur();
        const current = tile.play;
        const fileWarning = tile.desc.key === 'show26' && !windowsOnly(tile) && current.phase !== 'stopping' &&
            current.warning === 'show26GameFiles' ? t('play.show26GameFiles') : '';
        if ($('play-file-warning').textContent !== fileWarning) status('play-file-warning', fileWarning);
        const editionRefusal = editionRefusalLine(tile);
        const menu = editionMenuFile(editionRefusal);
        const localManifestFailure = current.result === 'localPipelineManifestUnreadable';
        const originalsKey = { originalsMissing: 'filesMissing', originalsSpace: 'space', originalsError: 'error' }[current.result];
        const result = menu ? t('originals.menu', { file: menu }) : editionRefusal ? t('play.editionVersionRequired') :
            originalsKey ? t('originals.' + originalsKey) :
            window.LauncherI18n.show26SetupError(current) || current.message || (current.result === 'runtimeInUse' ? t('runtimeRepair.inUse') :
            current.result && !localManifestFailure ? t('play.' + current.result,
                { code: current.code, port: current.code, reserved: current.code }) : '');
        const pipelineAdvice = tile.desc.key === 'show26' && !windowsOnly(tile) && !current.busy &&
            localManifestFailure && t('play.localPipelineManifestUnreadable');
        // After the stop wait the server had to be stopped: say so plainly.
        const message = [pipelineAdvice, result, current.serverStopTimedOut && t('play.serverStopTimedOut')].filter(Boolean).join(' ');
        status('play-result-text', message);
        status('play-result-log', editionRefusal ? [...editionRefusal].slice(0, 300).join('') : current.log);
        $('play-result').hidden = !message;
        $('play-result-cache').hidden = !pipelineAdvice;
        status('play-edition-menus', current.editionMenus ?
            t(current.editionMenus === 1 ? 'mods.editionMenusOne' : 'mods.editionMenus', { count: current.editionMenus }) : '');
        // Show 24's face import is skipped whole with a code the page translates; a pack with folder
        // entries on an engine that cannot read them, or one over the entry limit, uses mods.errors.
        const faceSkip = current.modCode ? t(`mods.faces.skip.${current.modCode}`, { name: redactProfilePaths(current.modOther || '') }) : '';
        const faceTranslated = current.modCode && faceSkip !== `mods.faces.skip.${current.modCode}`;
        const codedKey = current.modCode ? 'mods.errors.' + current.modCode : '';
        const codedText = codedKey ? t(codedKey, current.modValues || {}) : '';
        const codedTranslated = !!codedKey && codedText !== codedKey;
        status('play-mods-skipped', current.modsSkipped ? t(current.modsSkipped === 1 ? 'mods.skippedOne' : 'mods.skippedMany',
            { count: current.modsSkipped,
                name: faceTranslated ? t('mods.faces.title') : redactProfilePaths(current.modName || ''),
                reason: faceTranslated ? faceSkip
                    : codedTranslated ? codedText
                    : (current.modNoOp ? t('mods.noOp') : redactProfilePaths(current.modReason || '')) }) : '');
        // Online play could not start: this Play went offline, and the page says why in one line.
        status('play-online-notice', current.onlineNotice ? t('play.offlineNotice',
            { reason: t('play.offlineReason.' + current.onlineNotice) }) : '');
        status('player-name-warning', tile.nameSaveFailed ? t('playerName.saveFailed') : replacedNameNotice());
    }

    function playingShow24Online(tile) {
        return tile.desc.key === 'show24' && tile.play.phase === 'playing' && tile.play.online === true;
    }

    function paintShow24Match(tile) {
        const banner = $('show24-abandoned-match');
        const text = playingShow24Online(tile) && tile.show24Match?.abandoned ? t('online.abandonedMatch') : '';
        if (banner.textContent !== text) status('show24-abandoned-match', text);
    }

    async function followShow24Match(tile, match) {
        while (tile.show24Match === match) {
            const reply = await run('get-show24-match').catch(() => null);
            if (tile.show24Match !== match) return;
            match.abandoned = reply?.state === 'abandoned';
            if (isCurrent(tile)) paintShow24Match(tile);
            await sleep(6000);
        }
    }

    async function followPlay(tile) {
        if (tile.followingPlay) return;
        tile.followingPlay = true;
        try {
            do {
                tile.play = await run(tile.desc.commands.playStatus) || {};
                tile.serverPolls = tile.play.phase === 'server' ? (tile.serverPolls || 0) + 1 : 0;
                if (tile.desc.key === 'show26' && Object.hasOwn(tile.play, 'cardUseNotice'))
                    tile.game.cardUseNotice = tile.play.cardUseNotice;
                if (tile.play.phase === 'editionOriginals') tile.game = await run(tile.desc.commands.status) || {};
                if (playingShow24Online(tile)) {
                    if (!tile.show24Match) {
                        tile.show24Match = { abandoned: false };
                        followShow24Match(tile, tile.show24Match).catch(console.error);
                    }
                } else {
                    tile.show24Match = null;
                }
                paintHome();
                if (isCurrent(tile)) renderPlayResult();
                if (!tile.play.phase || tile.play.phase === 'idle') break;
                await sleep(250);
            } while (true);
            await gameState(tile);
            await Promise.all([refreshParts(), window.GameChannelView?.reread()]);
        } finally {
            tile.show24Match = null;
            if (isCurrent(tile)) paintShow24Match(tile);
            tile.followingPlay = false;
        }
    }

    // Play is ending (a server may be saving a match result): keep the window, show the status on the
    // playing tile, and close once Play has ended.
    async function closeAfterPlay(deadline) {
        if (state.closePending) return;
        state.closePending = true;
        const owner = tiles().find(tile => tile.play?.phase && tile.play.phase !== 'idle') ||
            tiles().find(tile => tile.followingPlay);
        if (owner && !isCurrent(owner)) await selectGame(owner.desc.key, { remember: false });
        else if (owner && state.page !== 'game') showPage('game');
        if (owner) followPlay(owner).catch(console.error);
        paintHome();
        do {
            await sleep(250);
            if (!(await run('get-close-work'))?.play) break;
            if (deadline && Date.now() >= deadline) {
                deadline = 0;
                requestLauncherClose().catch(console.error);
            }
        } while (state.closePending);
        if (!state.closePending) return;
        state.closePending = false;
        await run('close', { confirmed: true });
    }

    async function requestLauncherClose() {
        if (state.finishNamePrompt) { state.finishNamePrompt(true); return; }
        if (state.confirmingStartOver) {
            document.querySelector('#message-box [data-escape]')?.click();
            return;
        }
        if (state.confirmingClose) return;
        state.confirmingClose = true;
        try {
            if (state.closePending) {
                // Asked again while the server saves: close now and cut the save short, or keep waiting.
                await run('restore-minimized');
                const choice = await window.showMessageBox(t('play.closeNowTitle'), t('play.closeNowBody'),
                    [{ label: t('common.cancel'), cancel: true }, t('play.closeNow')]);
                if (choice === 1 && state.closePending) {
                    state.closePending = false;
                    await run('close', { confirmed: true, force: true });
                }
                return;
            }
            const work = await run('get-close-work') || {};
            if (work.startOver || tiles().some(tile => tile.startingOver)) return;
            const playOnly = work.play && !work.cards && !work.setup && !work.verify && !work.previewCards;
            const lines = [work.play && t('play.closeBody'), work.cards && t('cards.closeBody'),
                work.previewCards && t('cards.closePreview'), work.setup && t('cards.closeSetup'),
                work.verify && t('cards.closeVerify')].filter(Boolean);
            if (lines.length) {
                await run('restore-minimized');
                const choice = await window.showMessageBox(t(playOnly ? 'play.closeTitle' : 'cards.closeTitle'), lines.join(' '),
                    [{ label: t('common.cancel'), cancel: true }, t('play.stopClose')]);
                if (choice !== 1) return;
            }
            const deadline = Date.now() + 90000;
            if ((await run('close', lines.length ? { confirmed: true } : undefined))?.pending)
                closeAfterPlay(deadline).catch(console.error);
        } finally { state.confirmingClose = false; }
    }

    async function startPlay(mode) {
        const tile = cur();
        if (windowsOnly(tile) || tile.choosingInstall || tile.startingOver || tile.followingPlay || tile.startingPlay ||
            tile.game.originals?.busy || tile.game.originals?.state === 'missing' || tile.originalsAction ||
            (tile.desc.features.preview && (tile.cards.busy || tile.startingCards))) return;
        tile.startingPlay = true;
        delete tile.startOverResult;
        if (tile.desc.key === 'show26') {
            delete tile.play.warning;
            renderPlayResult();
        }
        paintHome();
        try {
            if (await offerUpdate(tile, mode !== 'offline') !== 'play') return;
            if (!await settleProgress(tile)) return;
            tile.nameSaveFailed = false;
            let name = state.settings.playerName;
            if (!tile.desc.features.preview && !name) {
                name = await promptForPlayerName();
                tile.nameSaveFailed = !await persistPlayerName(name);
                // Avoid repeating the prompt in this run if settings cannot be written.
                state.settings.playerName = name;
            }
            const started = await run(tile.desc.commands.play, tile.desc.features.preview ? { mode } : { playerName: name });
            tile.gameUpdate = null;
            if (started !== true) {
                // The launcher names what is still running (play.busyCards, play.busyVerify, ...).
                tile.play = { result: typeof started === 'string' && /^busy[A-Za-z]*$/.test(started) ? started : 'busy' };
                if (isCurrent(tile)) renderPlayResult();
                return;
            }
            if (isCurrent(tile)) rememberGame(tile.desc.key);
            // The one-time Discord notice: this Play is the first since the update, and presence is on.
            if (tile.desc.key !== 'show24intl' && state.settings.discordPresence !== false && state.settings.discordPresenceNotice === true) {
                state.presenceNotice = true;
                if (isCurrent(tile)) paintHome();
            }
            await followPlay(tile);
        } finally {
            tile.startingPlay = false;
            tile.gameUpdate = null;
            paintHome();
            // Restart now (a launcher update started from the prompt) waits for Play to settle.
            window.LauncherUpdate?.render();
        }
    }

    async function openCommunity() {
        if (await run('open-community') === true) return;
        const message = window.IS_OFFLINE ? 'support.communityOffline' : 'support.communityOpenFailed';
        window.showToast(t(message), 'error');
    }

    // The online play notes on the patch-notes site, one page per launcher language.
    const onlineHelpPages = {
        en: 'https://theshowpc.aethyrion.org/online.html',
        fr: 'https://theshowpc.aethyrion.org/fr/online.html',
        es: 'https://theshowpc.aethyrion.org/es/online.html',
        ru: 'https://theshowpc.aethyrion.org/ru/online.html'
    };

    async function openOnlineHelp() {
        const url = onlineHelpPages[window.LauncherI18n?.getLanguage()] || onlineHelpPages.en;
        if (await run('open-online-help', { url }) === true) return;
        window.showToast(t('online.moreDetailsFailed'), 'error');
    }

    function wireControls() {
        bind('community', 'click', openCommunity);
        bind('open-community', 'click', openCommunity);
        bind('online-more-details', 'click', openOnlineHelp);
        bind('settings', 'click', openSettings);
        bind('game-settings-open', 'click', () => openGameSettings('game-settings-open'));
        bind('cover-choose', 'click', () => {
            if (!cur().coverBusy) $('cover-file').click();
        });
        bind('cover-file', 'change', event => {
            const file = event.target.files[0];
            event.target.value = '';
            if (file) return changeCover(cur(), file);
        });
        bind('cover-reset', 'click', () => changeCover(cur()));
        bind('game-settings-back', 'click', () => returnHome(cur().settingsOpener || 'game-settings-open'));
        bind('manage-updates', 'click', () => openGameSettings('manage-updates', true));
        bind('game-update-badge', 'click', () => openGameSettings('game-update-badge', true));
        bind('support', 'click', () => openSupport());
        bind('minimize-button', 'click', () => run('minimize'));
        bind('maximize-button', 'click', () => run('toggle-maximize'));
        bind('close-button', 'click', requestLauncherClose);
        window.requestLauncherClose = requestLauncherClose;
        window.__setMaximized = value => {
            state.maximized = !!value;
            const button = $('maximize-button');
            button.classList.toggle('is-maximized', state.maximized);
            button.setAttribute('aria-label', t(state.maximized ? 'window.restore' : 'window.maximize'));
        };

        bind('save-player-name-play', 'click', () => state.finishNamePrompt?.(false));
        bind('dismiss-player-name', 'click', () => state.finishNamePrompt?.(true));
        bind('first-player-name', 'input', () => checkNameWhileTyping($('first-player-name'), 'first-player-name-error'));
        bind('player-name', 'input', () => checkNameWhileTyping($('player-name'), 'player-name-status'));
        bind('first-player-name', 'keydown', event => {
            if (event.key === 'Enter' && !event.isComposing) {
                event.preventDefault();
                state.finishNamePrompt?.(false);
            }
        });
        bind('play', 'click', () => startPlay('online'));
        bind('game-update-check', 'click', checkHomeUpdates);
        bind('show26-play-offline', 'click', () => startPlay('offline'));
        bind('show26-fetch-cards', 'click', () => fetchPreviewCards());
        bind('show26-verify-cards', 'click', () => verifyPreviewCards());
        bind('show26-card-repair', 'click', () => verifyPreviewCards(true));
        bind('show26-card-details', 'click', () => {
            const tile = cur();
            tile.cardDetails = !tile.cardDetails;
            paintShow26CardCheck(tile);
        });
        bind('show26-card-log', 'click', () => run('open-show26-card-log', {action: cur().cards.operation}));
        bind('show26-cancel-cards', 'click', async () => {
            const tile = cur();
            if (await run(tile.desc.commands.cancelCards) && tile.cards.busy) {
                tile.cards.canceling = true;
                paintHome();
            }
        });
        bind('game-more', 'click', async () => {
            const tile = cur();
            setGameMore($('game-more-menu').hidden, true);
            if ($('game-more-menu').hidden || !canOfferStartOver(tile)) return;
            const report = await run(tile.desc.commands.status);
            if (report && isCurrent(tile) && !$('game-more-menu').hidden) {
                tile.game.startOver = report.startOver;
                tile.game.startOverBusy = report.startOverBusy;
                paintStartOver(tile);
            }
        });
        bind('start-over', 'click', () => startOver(cur()));
        bind('start-over-folder', 'click', async () => {
            if (!await run('open-folder', { game: cur().desc.key, kind: 'start-over' }))
                window.showToast(t('startOver.folderUnavailable'), 'error');
        });
        bind('start-over-logs', 'click', () => run('open-logs'));
        document.addEventListener('click', event => {
            if (!$('game-more').parentElement.contains(event.target)) setGameMore(false);
        });
        bind('repair-runtime', 'click', () => changeRuntime(cur(), 'repair-runtime'));
        bind('update-runtime', 'click', () => changeRuntime(cur(), 'update-runtime', 'update'));
        document.addEventListener('game-runtime-action', ({ detail }) => {
            const tile = state.tiles[detail.game];
            if (tile) changeRuntime(tile, detail.button, detail.operation).catch(console.error);
        });
        document.addEventListener('game-channel-rendered', () => {
            mountGameUpdates();
            paintHomeVersions();
            if (cur()) paintOfflineNote(cur());
            paintHomeRuntime(cur());
            paintGameList();
            paintUpdateBadge();
        });
        bind('game-update-cancel', 'click', async () => {
            const owner = tiles().find(tile => tile.gameUpdate);
            const work = owner?.gameUpdate;
            if (!work || work.cancel) return;
            work.cancel = true;
            paintUpdateBar();
            if (work.stage === 'downloading') await run('cancel-game-channel', { game: owner.desc.key });
        });
        bind('game-update-dismiss', 'click', () => {
            state.updateBar = null;
            paintUpdateBar();
        });
        bind('home-runtime-action', 'click', () => homeRuntimeAction(cur(), true));
        bind('home-runtime-cancel', 'click', async () => {
            const tile = cur();
            tile.homeCanceling = true;
            paintHomeRuntime(tile);
            try {
                if (!await run('cancel-game-channel', { game: tile.desc.key })) tile.homeCanceling = false;
            }
            catch (error) {
                tile.homeCanceling = false;
                throw error;
            }
            finally {
                if (isCurrent(tile)) paintHomeRuntime(tile);
            }
        });
        bind('home-runtime-zip', 'click', () => openGameSettings('home-runtime-zip', true));
        bind('retry-launcher-version', 'click', () => window.LauncherUpdate.retry());
        bind('launcher-settings-update', 'click', () => updateLauncher());
        bind('stop-play', 'click', async () => {
            const tile = cur();
            if (await run(tile.desc.commands.stopPlay)) $('stop-play').disabled = true;
            await followPlay(tile);
        });
        bind('import-cards', 'click', async () => {
            const tile = cur();
            if ($('import-cards').disabled || !cardsSupported(tile)) return;
            const fast = tile.desc.key === show23Game.key && tile.cards.gameUpdate === true;
            if (!fast && !completedCardImport(tile) && !await confirmCardDownload(tile)) return;
            if (isCurrent(tile) && !$('import-cards').disabled) await startCards(tile);
        });
        bind('cancel-card-import', 'click', async () => {
            const tile = cur();
            if (await run('cancel-card-import', { game: tile.desc.key })) await refreshCards(tile);
            else if (tile.cards.wanted) window.showToast(t('settings.saveError'), 'error');
        });
        bind('verify', 'click', verify);
        bind('mods', 'click', () => {
            const key = cur().desc.key;
            if (!$(key + '-mods-panel')) {
                const panel = make('div', 'mods-view');
                panel.id = key + '-mods-panel';
                $('mods-panel').appendChild(panel);
            }
            for (const view of $('mods-panel').querySelectorAll('.mods-view')) view.hidden = view.id !== key + '-mods-panel';
            showPage('mods', 'mods-back');
            window.ModsView.render(key);
        });
        bind('mods-back', 'click', () => returnHome('mods'));
        bind('versus-open', 'click', async () => {
            rememberGame(state.current);
            showPage('versus', 'versus-back');
            await window.VersusView?.open(cur().desc.key);
        });
        bind('versus-back', 'click', () => returnHome('versus-open'));
        bind('refresh-diagnostics', 'click', diagnostics);
        bind('open-logs', 'click', () => run('open-logs'));
        bind('copy-diagnostics', 'click', () => copy(state.diagnostics, 'support.copied'));
        bind('save-logs', 'click', () => saveSupportLogs());
        bind('save-logs-choose', 'click', toggleSupportLogChoices);
        bind('save-logs-review', 'click', reviewSupportLogs);
        bind('save-logs-plan-save', 'click', () => saveSupportLogs(supportLogChoices()));
        bind('save-logs-plan-cancel', 'click', () => {
            hideSupportLogPlan();
            status('support-logs-status', '');
            $('save-logs-choose').focus();
        });
        bind('support-logs-settings', 'change', hideSupportLogPlan);
        bind('support-show-log', 'click', showSupportLog);
        bind('support-logs-game', 'change', () => {
            paintSupportLogsBusy();
            state.supportLogPath = '';
            $('support-show-log').hidden = true;
            hideSupportLogPlan();
            status('support-logs-status', '');
        });
        wireSetup();
        wireSettings();
    }

    function paintStartup() {
        const { waiting, deferred, notices } = state.startup;
        const known = new Set(['rebuilt', 'invalid-request', 'ignored-older', 'counter-write', 'fallback-write']);
        const lines = (notices || '').split('\n').filter(id => known.has(id)).map(id => t('startup.' + id));
        if (waiting) lines.unshift(t('startup.waiting'));
        if (deferred) lines.unshift(t('startup.deferred'));
        status('startup-notice', lines.join(' '));
        for (const element of document.querySelectorAll('#home-hero button, #settings-page, #game-settings-page, #setup, #mods-panel, #versus-panel')) {
            element.inert = !!(waiting || deferred);
        }
    }

    async function init() {
        // Until the native list arrives, the page shows the Show 23 tile as main.html does.
        state.games = [describe(show23Game)];
        state.tiles = { show23: newTile(state.games[0]) };
        state.current = 'show23';
        for (const button of document.querySelectorAll('#game-list [data-game]')) {
            button.addEventListener('click', () => selectGame(button.dataset.game).catch(console.error));
        }
        wireControls();
        window.paintLauncherSummary = paintUpdateSummary;
        window.launcherRuntimeVersion = runtimeVersion;
        window.launcherRuntimeSource = runtimeSource;
        window.launcherUpdating = key => tiles().some(tile => tile.desc.key === key && tile.gameUpdate);
        window.isLauncherRestartBlocked = restartBlocked;
        window.beforeGamePlay = beforeVersus;
        try {
            state.settings = await run('get-settings') || {};
            state.location = state.settings.portable ? 'portable' : 'installed';
            paintSettings();
            state.startup = await run('get-startup') || {};
            paintStartup();
            await loadGames(state.settings.lastGame || '');
            await Promise.all([...tiles().map(tile => gameState(tile)), refreshParts()]);
        } catch (error) {
            console.error(error);
            status('game-status', t('support.error'));
            await run('show');
            return;
        }
        await run('show');
        await run('confirm-launcher-started');
        if (state.startup.waiting) {
            for (let attempt = 0; state.startup.waiting && attempt < 55; ++attempt) {
                await sleep(100);
                state.startup = await run('get-startup') || { deferred: true };
            }
            if (state.startup.waiting) state.startup = { deferred: true };
            paintStartup();
            await Promise.all(tiles().map(tile => gameState(tile)));
            // Settings > Updates read each game's channel before the start was confirmed: read it again.
            await window.GameChannelView?.reread();
        }
        // Import from show23-pc that a show23-pc update asked for: only once the start is settled.
        window.MigrationView?.begin(!state.startup.waiting && !state.startup.deferred);
        if (!state.startup.deferred) await window.LauncherUpdate.init();
        if (!state.startup.deferred && !state.startup.waiting) await checkGameUpdates();
    }

    init().catch(console.error);
})();
