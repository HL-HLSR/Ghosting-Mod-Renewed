(() => {
  const I18N = {
    ru: {
      mainMenu: 'ГЛАВНОЕ МЕНЮ',
      paused: 'ПАУЗА',
      online: 'ONLINE',
      consoleBtn: 'Консоль (~)',
      heroSub: 'Спидран-мод на Source SDK 2013 · HL1 Movement Fun%',
      resume: 'Продолжить игру',
      newGame: 'Новая игра',
      loadGame: 'Загрузить игру',
      savesTitle: 'Сохранения',
      quickSave: 'Быстрое сохранение',
      servers: 'Серверы Ghosting',
      startRace: 'Начать гонку',
      myDemos: 'Мои демки',
      classicOptions: 'Настройки Source',
      bonusMaps: 'Бонусные карты',
      themesAndSettings: 'Темы HLSR и настройки',
      disconnect: 'Отключиться',
      quit: 'Выход',
      refresh: 'Обновить',
      nativeDialog: 'Окно VGUI',
      saveNow: 'Сохранить',
      load: 'Загрузить',
      del: 'Удалить',
      noSaves: 'Сохранения не найдены.',
      chapterPrefix: 'Глава',
      tabFav: 'Избранное',
      tabHist: 'История',
      connectedTo: 'Подключён к серверу:',
      addServer: 'Добавить',
      connect: 'Подключиться',
      remove: 'Удалить',
      colName: 'Название',
      colPlayers: 'Игроки',
      colMap: 'Карта / гонка',
      colPing: 'Пинг',
      colAddr: 'Адрес',
      playersOnServer: 'Игроки на сервере',
      noServers: 'Список пуст. Добавьте IP:порт сервера выше.',
      noPlayers: 'Выберите сервер с ответом, чтобы увидеть игроков.',
      asking: 'опрос...',
      noReply: 'нет ответа',
      secThemes: 'Темы оформления (HLSR Launcher)',
      paperAccent: 'Акцент «Бумаги»:',
      secGameplay: 'Геймплей и графика',
      secOptimize: 'SourceOptimizeTool',
      quitConfirmTitle: 'Выйти из игры?',
      quitConfirmDesc: 'Несохранённый прогресс текущей сессии будет потерян.',
      cancel: 'Отмена',
      quitYes: 'Выйти',
      savedToast: 'Сохранение создано',
      deletedToast: 'Сохранение удалено',
      connectingToast: 'Подключение к серверу...',
      searchPlaceholder: 'Поиск сохранений...',
      newSavePlaceholder: 'Имя нового сохранения...',
      srvPlaceholder: 'IP:порт (например, 127.0.0.1:22228)',
    },
    en: {
      mainMenu: 'MAIN MENU',
      paused: 'PAUSED',
      online: 'ONLINE',
      consoleBtn: 'Console (~)',
      heroSub: 'Source SDK 2013 Speedrun Mod · HL1 Movement Fun%',
      resume: 'Resume Game',
      newGame: 'New Game',
      loadGame: 'Load Game',
      savesTitle: 'Saved Games',
      quickSave: 'Quick Save',
      servers: 'Ghosting Servers',
      startRace: 'Start Race',
      myDemos: 'My Demos',
      classicOptions: 'Source Options',
      bonusMaps: 'Bonus Maps',
      themesAndSettings: 'HLSR Themes & Settings',
      disconnect: 'Disconnect',
      quit: 'Quit',
      refresh: 'Refresh',
      nativeDialog: 'VGUI Dialog',
      saveNow: 'Save',
      load: 'Load',
      del: 'Delete',
      noSaves: 'No save files found.',
      chapterPrefix: 'Chapter',
      tabFav: 'Favorites',
      tabHist: 'History',
      connectedTo: 'Connected to:',
      addServer: 'Add',
      connect: 'Connect',
      remove: 'Remove',
      colName: 'Name',
      colPlayers: 'Players',
      colMap: 'Map / Race',
      colPing: 'Ping',
      colAddr: 'Address',
      playersOnServer: 'Players on server',
      noServers: 'List is empty. Add a server IP:port above.',
      noPlayers: 'Select an online server to view players.',
      asking: 'asking...',
      noReply: 'no reply',
      secThemes: 'Themes (HLSR Launcher)',
      paperAccent: 'Paper accent:',
      secGameplay: 'Gameplay & Video',
      secOptimize: 'SourceOptimizeTool',
      quitConfirmTitle: 'Quit Game?',
      quitConfirmDesc: 'Any unsaved progress in the current session will be lost.',
      cancel: 'Cancel',
      quitYes: 'Quit',
      savedToast: 'Game saved',
      deletedToast: 'Save deleted',
      connectingToast: 'Connecting to server...',
      searchPlaceholder: 'Search saves...',
      newSavePlaceholder: 'New save name...',
      srvPlaceholder: 'IP:port (e.g. 127.0.0.1:22228)',
    },
  };

  const RACE_PHASES = ['', 'Lobby', 'Countdown', 'Loading', 'Staging', 'Start!', 'Racing'];

  let lang = 'ru';
  let langManual = false;
  let activeView = 'home';
  let state = { inGame: false, mapName: '', ghVersion: '—', onlineConnected: false, uiLanguage: 'russian' };

  let currentTheme = localStorage.getItem('hlsr_cef_theme') || 'hlsr';
  let currentPaperAccent = localStorage.getItem('hlsr_cef_paper_accent') || 'clay';

  let chaptersCache = [];
  let savesCache = [];
  let serversData = { online: false, connectedIp: '', connectedPort: 0, favorites: [], history: [], lan: [] };
  let serverTab = 'favorites';
  let selectedServerAddr = '';
  let serverPollTimer = null;
  let toastTimer = null;

  const $ = (s) => document.querySelector(s);
  const $$ = (s) => Array.from(document.querySelectorAll(s));

  function t(key) {
    return (I18N[lang] && I18N[lang][key]) || I18N.en[key] || key;
  }

  function showToast(text) {
    const el = $('#toast');
    el.textContent = text;
    el.classList.remove('hidden');
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => el.classList.add('hidden'), 2200);
  }

  function applyThemeNow() {
    if (!window.HLSR_THEMES) return;
    window.HLSR_THEMES.applyTheme($('#app'), currentTheme, currentPaperAccent);
    localStorage.setItem('hlsr_cef_theme', currentTheme);
    localStorage.setItem('hlsr_cef_paper_accent', currentPaperAccent);
    renderThemePicker();
  }

  function renderThemePicker() {
    if (!window.HLSR_THEMES) return;
    const grid = $('#themes-grid');
    grid.innerHTML = '';
    window.HLSR_THEMES.THEMES.forEach((th) => {
      const card = document.createElement('button');
      card.className = 'theme-card' + (th.id === currentTheme ? ' active' : '');
      card.innerHTML = `
        <div class="theme-swatch">
          <span style="background:${th.swatch[0]}"></span>
          <span style="background:${th.swatch[1]}"></span>
          <span style="background:${th.swatch[2]}"></span>
        </div>
        <div class="theme-name">${lang === 'ru' ? th.titleRu : th.titleEn}</div>
        <div class="theme-hint">${lang === 'ru' ? th.hintRu : th.hintEn}</div>
      `;
      card.addEventListener('click', () => {
        currentTheme = th.id;
        applyThemeNow();
      });
      grid.appendChild(card);
    });

    const paperRow = $('#paper-accents-row');
    const isPaper = currentTheme === 'paper';
    paperRow.classList.toggle('hidden', !isPaper);
    if (isPaper) {
      const dots = $('#paper-accents-dots');
      dots.innerHTML = '';
      window.HLSR_THEMES.PAPER_ACCENTS.forEach((ac) => {
        const b = document.createElement('button');
        b.className = 'accent-dot' + (ac.id === currentPaperAccent ? ' active' : '');
        b.style.background = ac.color;
        b.title = lang === 'ru' ? ac.titleRu : ac.titleEn;
        b.addEventListener('click', () => {
          currentPaperAccent = ac.id;
          applyThemeNow();
        });
        dots.appendChild(b);
      });
    }
  }

  function applyI18n() {
    $('#btn-lang').textContent = lang.toUpperCase();
    $$('[data-i18n]').forEach((el) => { el.textContent = t(el.dataset.i18n); });
    $('#save-search').placeholder = t('searchPlaceholder');
    $('#new-save-name').placeholder = t('newSavePlaceholder');
    $('#srv-add-input').placeholder = t('srvPlaceholder');
    updateStateUi();
    renderThemePicker();
    if (chaptersCache.length) renderChapters();
    if (activeView === 'saves') renderSaves();
    if (activeView === 'servers') renderServers();
  }

  function updateHudUi() {
    const isHud = !!state.hudMode;
    $('#app').classList.toggle('is-hud-mode', isHud);
    $('#hud-overlay').classList.toggle('hidden', !isHud);
    if (!isHud || !state.hud) return;

    const h = state.hud;
    const hp = Math.max(0, h.hp || 0);
    $('#hud-hp').textContent = String(hp);
    $('#hud-hp-bar').style.width = `${Math.min(100, hp)}%`;
    $('#hud-hp-card').classList.toggle('low-hp', hp > 0 && hp <= 25);

    const showSuit = !!h.suit || (h.armor || 0) > 0;
    $('#hud-armor-card').classList.toggle('hidden', !showSuit);
    if (showSuit) {
      const ar = Math.max(0, h.armor || 0);
      $('#hud-armor').textContent = String(ar);
      $('#hud-armor-bar').style.width = `${Math.min(100, ar)}%`;
    }

    const ups = Math.max(0, h.speed || 0);
    $('#hud-ups').textContent = String(ups);
    $('#hud-ups-bar').style.width = `${Math.min(100, (ups / 800) * 100)}%`;

    const hasAmmo = (h.clip1 >= 0 || h.ammo1 >= 0);
    $('#hud-ammo-card').classList.toggle('hidden', !hasAmmo);
    if (hasAmmo) {
      $('#hud-clip').textContent = h.clip1 >= 0 ? String(h.clip1) : String(Math.max(0, h.ammo1));
      $('#hud-reserve').textContent = h.clip1 >= 0 ? String(Math.max(0, h.ammo1)) : '—';
      const altEl = $('#hud-alt');
      altEl.classList.toggle('hidden', !(h.ammo2 > 0));
      if (h.ammo2 > 0) altEl.textContent = `+${h.ammo2}`;
    }
  }

  function updateStateUi() {
    updateHudUi();
    const inGame = !!state.inGame;
    const online = !!state.onlineConnected;
    $('#pill-mode-text').textContent = inGame ? t('paused') : t('mainMenu');
    $('#pill-ver').textContent = state.ghVersion ? `v${state.ghVersion}` : 'v—';
    $('#pill-online').classList.toggle('hidden', !online);

    const mapPill = $('#pill-map');
    if (inGame && state.mapName) {
      mapPill.textContent = state.mapName.replace(/^maps[\\/]/i, '').replace(/\.bsp$/i, '');
      mapPill.classList.remove('hidden');
    } else {
      mapPill.classList.add('hidden');
    }

    $('#btn-primary-label').textContent = inGame ? t('resume') : t('newGame');
    $('#btn-quicksave').classList.toggle('hidden', !inGame);
    $('#new-save-row').classList.toggle('hidden', !inGame);
    $('#btn-home-disconnect').classList.toggle('hidden', !inGame && !online);
    $('#btn-home-race').classList.toggle('hidden', !(inGame && online));
  }

  function onEngineState(newState) {
    state = Object.assign({}, state, newState || {});
    if (!langManual && state.uiLanguage) {
      const det = state.uiLanguage.toLowerCase().startsWith('rus') ? 'ru' : 'en';
      if (det !== lang) {
        lang = det;
        applyI18n();
        return;
      }
    }
    updateStateUi();
  }

  function switchView(viewName) {
    activeView = viewName;
    $$('.rail-btn[data-view]').forEach((b) => b.classList.toggle('active', b.dataset.view === viewName));
    ['home', 'chapters', 'saves', 'servers', 'settings'].forEach((v) => {
      $(`#view-${v}`).classList.toggle('hidden', v !== viewName);
    });

    clearInterval(serverPollTimer);
    serverPollTimer = null;

    if (viewName === 'chapters') loadChapters();
    else if (viewName === 'saves') loadSaves();
    else if (viewName === 'settings') { renderThemePicker(); loadSettings(); }
    else if (viewName === 'servers') {
      if (window.bttrui) window.bttrui.refreshServers();
      loadServers();
      serverPollTimer = setInterval(loadServers, 1000);
    }
  }

  async function loadChapters() {
    if (!window.bttrui) return;
    const data = await window.bttrui.getChapters();
    chaptersCache = (data && data.chapters) || [];
    renderChapters();
  }

  function renderChapters() {
    const grid = $('#chapters-grid');
    grid.innerHTML = '';
    chaptersCache.forEach((ch) => {
      const btn = document.createElement('button');
      btn.className = 'chapter-card';
      btn.innerHTML = `
        <span class="chapter-num">${t('chapterPrefix')} ${ch.number}</span>
        <span class="chapter-title">${lang === 'ru' ? ch.titleRu : ch.titleEn}</span>
        <span class="chapter-map">${ch.map}</span>
      `;
      btn.addEventListener('click', () => window.bttrui.cmd(`map ${ch.map}`));
      grid.appendChild(btn);
    });
  }

  async function loadSaves() {
    if (!window.bttrui) return;
    const list = await window.bttrui.getSaves();
    savesCache = Array.isArray(list) ? list : [];
    renderSaves();
  }

  function formatSize(bytes) {
    if (!bytes) return '0 KB';
    if (bytes < 1024 * 1024) return `${Math.max(1, Math.round(bytes / 1024))} KB`;
    return `${(bytes / (1024 * 1024)).toFixed(1)} MB`;
  }

  function renderSaves() {
    const el = $('#saves-list');
    const q = ($('#save-search').value || '').trim().toLowerCase();
    const list = savesCache.filter((s) => !q || s.name.toLowerCase().includes(q));
    if (!list.length) {
      el.innerHTML = `<div class="item-sub">${t('noSaves')}</div>`;
      return;
    }
    el.innerHTML = '';
    list.forEach((sv) => {
      const row = document.createElement('div');
      row.className = 'list-card';
      row.innerHTML = `
        <div>
          <div class="item-title">${sv.name}</div>
          <div class="item-sub">${sv.modified} · ${formatSize(sv.sizeBytes)}</div>
        </div>
        <div style="display:flex;gap:8px;">
          <button class="btn-primary" data-load="1">${t('load')}</button>
          <button class="btn-danger" data-del="1">${t('del')}</button>
        </div>
      `;
      row.querySelector('[data-load]').addEventListener('click', () => window.bttrui.cmd(`load "${sv.name}"`));
      row.querySelector('[data-del]').addEventListener('click', async () => {
        if (await window.bttrui.deleteSave(sv.name)) {
          showToast(t('deletedToast'));
          loadSaves();
        }
      });
      el.appendChild(row);
    });
  }

  async function loadServers() {
    if (!window.bttrui) return;
    const data = await window.bttrui.getServers();
    if (data && typeof data === 'object') {
      serversData = data;
      renderServers();
    }
  }

  function renderServers() {
    const banner = $('#online-banner');
    banner.classList.toggle('hidden', !serversData.online);
    if (serversData.online) {
      $('#online-banner-addr').textContent = `${serversData.connectedIp}:${serversData.connectedPort}`;
    }

    const list = serversData[serverTab] || [];
    const tbody = $('#servers-tbody');
    tbody.innerHTML = '';

    if (!list.length) {
      tbody.innerHTML = `<tr><td colspan="5" class="item-sub" style="padding:18px;">${t('noServers')}</td></tr>`;
      renderServerPlayers(null);
      return;
    }

    let selectedObj = null;
    list.forEach((srv) => {
      const tr = document.createElement('tr');
      if (srv.address === selectedServerAddr) {
        tr.className = 'selected';
        selectedObj = srv;
      }

      let pingHtml = `<span class="ping-off">${srv.state === 1 ? t('asking') : t('noReply')}</span>`;
      if (srv.haveInfo && srv.ping >= 0) {
        const cls = srv.ping < 60 ? 'ping-good' : (srv.ping < 120 ? 'ping-med' : 'ping-bad');
        pingHtml = `<span class="${cls}">${srv.ping} ms</span>`;
      }

      const playersStr = srv.haveInfo ? `${srv.players} / ${srv.maxPlayers}` : '—';
      const raceText = srv.race > 0 && RACE_PHASES[srv.race] ? ` (${RACE_PHASES[srv.race]})` : '';
      const mapStr = srv.haveInfo ? `${srv.map || '—'}${raceText}` : '—';

      tr.innerHTML = `
        <td><strong>${srv.name}</strong></td>
        <td>${playersStr}</td>
        <td style="font-family:var(--l-mono);font-size:12px;">${mapStr}</td>
        <td>${pingHtml}</td>
        <td style="font-family:var(--l-mono);font-size:12px;color:var(--l-text-dim);">${srv.address}</td>
      `;
      tr.addEventListener('click', () => {
        selectedServerAddr = srv.address;
        renderServers();
      });
      tr.addEventListener('dblclick', async () => {
        selectedServerAddr = srv.address;
        await window.bttrui.connectServer(srv.address);
        showToast(t('connectingToast'));
      });
      tbody.appendChild(tr);
    });

    renderServerPlayers(selectedObj);
  }

  function renderServerPlayers(srv) {
    const box = $('#srv-players-list');
    if (!srv || !srv.haveInfo || !srv.playerList || !srv.playerList.length) {
      box.innerHTML = `<div class="item-sub">${t('noPlayers')}</div>`;
      return;
    }
    box.innerHTML = '';
    srv.playerList.forEach((pl) => {
      const row = document.createElement('div');
      row.className = 'player-row';
      const tags = [];
      if (pl.hlsr) tags.push('HLSR');
      if (pl.op) tags.push('OP');
      if (pl.runner) tags.push('RACE');
      else if (pl.spectating) tags.push('SPEC');
      row.innerHTML = `
        <span>${pl.name}</span>
        <span style="display:flex;gap:4px;">${tags.map((g) => `<span class="badge">${g}</span>`).join('')}</span>
      `;
      box.appendChild(row);
    });
  }

  const SETTING_CVARS = [
    'fov_desired', 'fps_max', 'sensitivity', 'volume', 'gh_cef_hud', 'cl_showpos', 'cl_showfps',
    'gh_optimize_all', 'gh_optimize_load', 'gh_optimize_materials', 'gh_optimize_saveloadfreeze',
  ];

  function updateSliderVisual(inputEl, trackEl) {
    const min = parseFloat(inputEl.min);
    const max = parseFloat(inputEl.max);
    const val = parseFloat(inputEl.value);
    const def = parseFloat(inputEl.dataset.default);
    const pct = max > min ? ((val - min) / (max - min)) * 100 : 0;
    const defPct = max > min ? ((def - min) / (max - min)) * 100 : 0;
    trackEl.style.setProperty('--to', `${Math.max(0, Math.min(100, pct)).toFixed(2)}%`);
    trackEl.style.setProperty('--default', `${Math.max(0, Math.min(100, defPct)).toFixed(2)}%`);
    trackEl.classList.toggle('is-default', Math.abs(val - def) < 0.001);
  }

  async function loadSettings() {
    if (!window.bttrui) return;
    const cv = (await window.bttrui.getCvars(SETTING_CVARS)) || {};
    const fov = parseFloat(cv.fov_desired ?? 90);
    $('#cv-fov').value = String(isNaN(fov) ? 90 : fov);
    $('#val-fov').textContent = String(Math.round(isNaN(fov) ? 90 : fov));
    updateSliderVisual($('#cv-fov'), $('#track-fov'));
    $('#cv-fps').value = cv.fps_max ?? '300';
    $('#cv-sens').value = cv.sensitivity ?? '3';
    const vol = parseFloat(cv.volume ?? 0.5);
    $('#cv-vol').value = String(isNaN(vol) ? 0.5 : vol);
    $('#val-vol').textContent = (isNaN(vol) ? 0.5 : vol).toFixed(2);
    updateSliderVisual($('#cv-vol'), $('#track-vol'));
    $('#cv-cef-hud').checked = parseInt(cv.gh_cef_hud ?? '1', 10) > 0;
    $('#cv-showpos').checked = parseInt(cv.cl_showpos ?? '0', 10) > 0;
    $('#cv-showfps').checked = parseInt(cv.cl_showfps ?? '0', 10) > 0;
    $('#cv-opt-all').checked = parseInt(cv.gh_optimize_all ?? '1', 10) > 0;
    $('#cv-opt-load').checked = parseInt(cv.gh_optimize_load ?? '1', 10) > 0;
    $('#cv-opt-mat').checked = parseInt(cv.gh_optimize_materials ?? '1', 10) > 0;
    $('#cv-opt-freeze').checked = parseInt(cv.gh_optimize_saveloadfreeze ?? '1', 10) > 0;
  }

  function bindEvents() {
    $$('.rail-btn[data-view]').forEach((b) => b.addEventListener('click', () => switchView(b.dataset.view)));
    $$('[data-jump]').forEach((b) => b.addEventListener('click', () => switchView(b.dataset.jump)));

    $('#btn-primary-cta').addEventListener('click', () => {
      if (state.inGame) window.bttrui.menuCmd('ResumeGame');
      else switchView('chapters');
    });

    $('#btn-quicksave').addEventListener('click', () => {
      window.bttrui.cmd('save quick');
      showToast(t('savedToast'));
    });

    $('#btn-home-servers').addEventListener('click', () => switchView('servers'));
    $('#btn-home-race').addEventListener('click', () => window.bttrui.startRace());
    $('#btn-home-disconnect').addEventListener('click', () => {
      if (state.onlineConnected) window.bttrui.disconnectServer();
      else window.bttrui.cmd('disconnect');
    });

    $('#btn-mydemos').addEventListener('click', () => window.bttrui.openMyDemos());
    $('#btn-source-options').addEventListener('click', () => window.bttrui.openNative('OpenOptionsDialog'));
    $('#btn-bonus-maps').addEventListener('click', () => window.bttrui.openNative('OpenBonusMapsDialog'));
    $('#btn-native-load').addEventListener('click', () => window.bttrui.openNative('OpenLoadGameDialog'));

    const openQuit = () => $('#modal-quit').classList.remove('hidden');
    $('#rail-quit').addEventListener('click', openQuit);
    $('#btn-home-quit').addEventListener('click', openQuit);
    $('#btn-quit-cancel').addEventListener('click', () => $('#modal-quit').classList.add('hidden'));
    $('#btn-quit-yes').addEventListener('click', () => window.bttrui.cmd('quit'));

    $('#btn-lang').addEventListener('click', () => {
      langManual = true;
      lang = lang === 'ru' ? 'en' : 'ru';
      applyI18n();
    });
    $('#btn-console').addEventListener('click', () => window.bttrui.cmd('toggleconsole'));
    $('#btn-reload').addEventListener('click', () => window.bttrui.reload());
    if ($('#btn-vgui')) $('#btn-vgui').addEventListener('click', () => window.bttrui.setEnabled(false));

    // Saves
    $('#save-search').addEventListener('input', renderSaves);
    $('#btn-refresh-saves').addEventListener('click', loadSaves);
    $('#btn-create-save').addEventListener('click', () => {
      const raw = ($('#new-save-name').value || '').trim().replace(/[^a-zA-Z0-9_\-]/g, '_');
      const name = raw || `gh_${Date.now()}`;
      window.bttrui.cmd(`save "${name}"`);
      $('#new-save-name').value = '';
      showToast(`${t('savedToast')}: ${name}`);
      setTimeout(loadSaves, 500);
    });

    // Servers
    $$('#server-tabs .tab-btn').forEach((b) => {
      b.addEventListener('click', () => {
        serverTab = b.dataset.tab;
        $$('#server-tabs .tab-btn').forEach((x) => x.classList.toggle('active', x === b));
        renderServers();
      });
    });
    $('#btn-srv-refresh').addEventListener('click', () => {
      window.bttrui.refreshServers();
      loadServers();
    });
    $('#btn-srv-add').addEventListener('click', async () => {
      const addr = ($('#srv-add-input').value || '').trim();
      if (!addr) return;
      await window.bttrui.addServer(addr);
      $('#srv-add-input').value = '';
      window.bttrui.refreshServers();
      setTimeout(loadServers, 250);
    });
    $('#btn-srv-remove').addEventListener('click', async () => {
      if (!selectedServerAddr) return;
      await window.bttrui.removeServer(selectedServerAddr);
      selectedServerAddr = '';
      loadServers();
    });
    $('#btn-srv-connect').addEventListener('click', async () => {
      if (!selectedServerAddr) return;
      await window.bttrui.connectServer(selectedServerAddr);
      showToast(t('connectingToast'));
    });
    $('#btn-srv-disconnect').addEventListener('click', () => {
      window.bttrui.disconnectServer();
      setTimeout(loadServers, 300);
    });
    $('#btn-srv-race').addEventListener('click', () => window.bttrui.startRace());

    // Settings
    $('#cv-fov').addEventListener('input', (e) => {
      $('#val-fov').textContent = e.target.value;
      updateSliderVisual(e.target, $('#track-fov'));
      window.bttrui.setCvar('fov_desired', e.target.value);
    });
    $('#cv-fov').addEventListener('dblclick', (e) => {
      e.target.value = e.target.dataset.default;
      e.target.dispatchEvent(new Event('input'));
    });
    $('#cv-fps').addEventListener('change', (e) => window.bttrui.setCvar('fps_max', e.target.value));
    $('#cv-sens').addEventListener('change', (e) => window.bttrui.setCvar('sensitivity', e.target.value));
    $('#cv-vol').addEventListener('input', (e) => {
      $('#val-vol').textContent = parseFloat(e.target.value).toFixed(2);
      updateSliderVisual(e.target, $('#track-vol'));
      window.bttrui.setCvar('volume', e.target.value);
    });
    $('#cv-vol').addEventListener('dblclick', (e) => {
      e.target.value = e.target.dataset.default;
      e.target.dispatchEvent(new Event('input'));
    });
    $('#cv-cef-hud').addEventListener('change', (e) => window.bttrui.setCvar('gh_cef_hud', e.target.checked ? '1' : '0'));
    $('#cv-showpos').addEventListener('change', (e) => window.bttrui.setCvar('cl_showpos', e.target.checked ? '1' : '0'));
    $('#cv-showfps').addEventListener('change', (e) => window.bttrui.setCvar('cl_showfps', e.target.checked ? '1' : '0'));
    $('#cv-opt-all').addEventListener('change', (e) => window.bttrui.setCvar('gh_optimize_all', e.target.checked ? '1' : '0'));
    $('#cv-opt-load').addEventListener('change', (e) => window.bttrui.setCvar('gh_optimize_load', e.target.checked ? '1' : '0'));
    $('#cv-opt-mat').addEventListener('change', (e) => window.bttrui.setCvar('gh_optimize_materials', e.target.checked ? '1' : '0'));
    $('#cv-opt-freeze').addEventListener('change', (e) => window.bttrui.setCvar('gh_optimize_saveloadfreeze', e.target.checked ? '1' : '0'));
  }

  async function init() {
    applyThemeNow();
    bindEvents();
    applyI18n();
    if (window.bttrui) {
      window.bttrui.onState(onEngineState);
      const st = await window.bttrui.getState();
      onEngineState(st);
    }
  }

  init();
})();
