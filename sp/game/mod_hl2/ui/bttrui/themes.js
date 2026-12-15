// Exact port of HL-HLSR/HLSR (branch: electron) launcher-themes.js
(function () {
  function accent(hex, rgb, hover, pressed, contrastText) {
    return {
      "--accent": hex,
      "--accent-rgb": rgb,
      "--accent-hover": hover,
      "--accent-pressed": pressed,
      "--accent-soft": `rgba(${rgb}, 0.16)`,
      "--accent-border": `rgba(${rgb}, 0.55)`,
      "--accent-focus": hover,
      "--accent-contrast-text": contrastText || "#FFFFFF",
      "--accent-color": hex,
      "--btn-ready-bg": hex,
      "--btn-ready-hover": hover,
      "--btn-ready-pressed": pressed,
      "--btn-ready-glow": `rgba(${rgb}, 0.34)`,
      "--btn-ready-text": contrastText || "#FFFFFF",
    };
  }

  function surfaces(bg, raised, modal, nav, scrimTop, scrimBottom) {
    return {
      "--l-bg": bg,
      "--l-bg-raised": raised,
      "--l-surface-solid": raised,
      "--l-modal-bg": modal,
      "--l-modal-nav": nav,
      "--l-modal-bar": nav,
      "--l-app-scrim": `linear-gradient(180deg, ${scrimTop} 0%, ${scrimBottom} 100%)`,
    };
  }

  function tones(shade, deep, panel, tint, dim, faint, railGame, railIcon) {
    return {
      "--l-shade-rgb": shade,
      "--l-deep-rgb": deep,
      "--l-panel-rgb": panel,
      "--l-tint-rgb": tint,
      "--l-text-dim": dim,
      "--l-text-faint": faint,
      "--l-rail-game": railGame,
      "--l-rail-icon": railIcon,
    };
  }

  const PAPER_ACCENTS = [
    { id: "clay",  titleRu: "Глина",  titleEn: "Clay",  color: "#D5876D", vars: accent("#D5876D", "213, 135, 109", "#EFA38B", "#BF725A", "#231313") },
    { id: "rose",  titleRu: "Роза",   titleEn: "Rose",  color: "#D78AA8", vars: accent("#D78AA8", "215, 138, 168", "#EBB0CA", "#C07493", "#24131D") },
    { id: "amber", titleRu: "Янтарь", titleEn: "Amber", color: "#D5AA6B", vars: accent("#D5AA6B", "213, 170, 107", "#EBC38B", "#BE9457", "#251B0E") },
    { id: "sea",   titleRu: "Море",   titleEn: "Sea",   color: "#80B2BA", vars: accent("#80B2BA", "128, 178, 186", "#A6D2D5", "#6C9DA5", "#102024") },
  ];

  const THEMES = [
    {
      id: "hlsr",
      titleRu: "HLSR",
      titleEn: "HLSR",
      hintRu: "Фирменный синий",
      hintEn: "Signature cyan",
      swatch: ["#0b0e13", "#12161d", "#00ABFF"],
      vars: Object.assign(
        accent("#00ABFF", "0, 171, 255", "#2FBAFF", "#008BDB", "#FFFFFF"),
        surfaces("#0b0e13", "#10141b", "rgba(15, 19, 26, 0.88)", "rgba(11, 14, 19, 0.86)", "rgba(8, 12, 18, 0.36)", "rgba(6, 9, 14, 0.62)"),
        tones("8, 12, 18", "13, 18, 26", "18, 24, 34", "140, 205, 255", "#98a1ac", "#5e6773", "#c4cdd8", "#8c97a6")
      ),
    },
    {
      id: "lambda",
      titleRu: "Лямбда",
      titleEn: "Lambda",
      hintRu: "Оранжевый HEV",
      hintEn: "HEV Orange",
      swatch: ["#100b08", "#1a1310", "#FF7A1C"],
      vars: Object.assign(
        accent("#FF7A1C", "255, 122, 28", "#FF9445", "#E0650E", "#FFFFFF"),
        surfaces("#100b08", "#17110d", "rgba(26, 19, 16, 0.90)", "rgba(20, 15, 11, 0.88)", "rgba(20, 10, 4, 0.36)", "rgba(14, 7, 3, 0.62)"),
        tones("14, 9, 6", "24, 15, 9", "38, 24, 15", "255, 176, 120", "#c4b0a0", "#87725f", "#c6b8ab", "#9e8877")
      ),
    },
    {
      id: "resonance",
      titleRu: "Резонанс",
      titleEn: "Resonance",
      hintRu: "Изумрудный каскад",
      hintEn: "Emerald cascade",
      swatch: ["#08100b", "#0f1912", "#3EE07A"],
      vars: Object.assign(
        accent("#2FCF6C", "47, 207, 108", "#4FE086", "#22B058", "#04170B"),
        surfaces("#08100b", "#0d1510", "rgba(15, 25, 18, 0.90)", "rgba(11, 19, 14, 0.88)", "rgba(3, 14, 7, 0.36)", "rgba(2, 10, 5, 0.62)"),
        tones("5, 13, 8", "8, 21, 13", "14, 34, 21", "120, 235, 160", "#a4c3ad", "#67846f", "#b1c3b6", "#7c9885")
      ),
    },
    {
      id: "combine",
      titleRu: "Альянс",
      titleEn: "Combine",
      hintRu: "Холодная Цитадель",
      hintEn: "Citadel teal",
      swatch: ["#0a1014", "#111a20", "#5CD6E6"],
      vars: Object.assign(
        accent("#3EC4D6", "62, 196, 214", "#62D4E3", "#2BA7B8", "#03181C"),
        surfaces("#0a1014", "#0f171c", "rgba(17, 26, 32, 0.90)", "rgba(12, 20, 24, 0.88)", "rgba(5, 13, 18, 0.38)", "rgba(3, 9, 13, 0.64)"),
        tones("5, 12, 16", "8, 20, 26", "13, 31, 39", "110, 220, 235", "#a2bfc5", "#68868e", "#acbcc0", "#7b949a")
      ),
    },
    {
      id: "xen",
      titleRu: "Зен",
      titleEn: "Xen",
      hintRu: "Фиолетовый кристалл",
      hintEn: "Crystal violet",
      swatch: ["#0e0a16", "#171021", "#B07CFF"],
      vars: Object.assign(
        accent("#A06BFF", "160, 107, 255", "#B489FF", "#8752E6", "#FFFFFF"),
        surfaces("#0e0a16", "#140e1e", "rgba(23, 16, 33, 0.90)", "rgba(17, 12, 26, 0.88)", "rgba(16, 6, 28, 0.36)", "rgba(10, 4, 20, 0.62)"),
        tones("11, 7, 18", "17, 11, 28", "28, 17, 45", "195, 160, 255", "#b6aacb", "#7b6e93", "#bbb3c9", "#8e81a7")
      ),
    },
    {
      id: "steam2003",
      titleRu: "Steam 2003",
      titleEn: "Steam 2003",
      hintRu: "Классическая олива",
      hintEn: "Classic olive",
      swatch: ["#3e4637", "#4c5844", "#C4B550"],
      vars: Object.assign(
        accent("#C4B550", "196, 181, 80", "#D6C863", "#A99A3E", "#1D2116"),
        surfaces("#2a3025", "#353d2f", "rgba(62, 70, 55, 0.92)", "rgba(53, 61, 47, 0.90)", "rgba(40, 46, 34, 0.44)", "rgba(30, 35, 26, 0.68)"),
        tones("30, 35, 26", "42, 48, 37", "62, 70, 55", "196, 205, 180", "#a8b29c", "#7d8873", "#c9cfbf", "#a3ad97"),
        {
          "--l-border": "rgba(255, 255, 255, 0.12)",
          "--l-modal-border": "rgba(136, 145, 128, 0.48)",
        }
      ),
    },
    {
      id: "midnight",
      titleRu: "Полночь",
      titleEn: "Midnight",
      hintRu: "Чистый OLED-чёрный",
      hintEn: "Pure OLED black",
      swatch: ["#000000", "#0a0a0b", "#E8ECF1"],
      vars: Object.assign(
        accent("#E8ECF1", "232, 236, 241", "#FFFFFF", "#C9CED6", "#0A0B0D"),
        surfaces("#000000", "#070708", "rgba(10, 10, 11, 0.92)", "rgba(5, 5, 6, 0.90)", "rgba(0, 0, 0, 0.45)", "rgba(0, 0, 0, 0.72)"),
        tones("0, 0, 0", "8, 8, 9", "18, 18, 20", "255, 255, 255", "#a7aaaf", "#6c6f75", "#b5b8bc", "#85888d"),
        { "--l-switch-thumb-on": "#0A0B0D" }
      ),
    },
    {
      id: "liquid-glass",
      titleRu: "Жидкое стекло",
      titleEn: "Liquid Glass",
      hintRu: "Полупрозрачный iOS-блюр",
      hintEn: "Frosted translucent glass",
      swatch: ["#1b2330", "rgba(255, 255, 255, 0.22)", "#0A84FF"],
      vars: Object.assign(
        accent("#0A84FF", "10, 132, 255", "#409CFF", "#0071E3", "#FFFFFF"),
        surfaces("#0d1118", "rgba(255, 255, 255, 0.08)", "rgba(24, 28, 36, 0.56)", "rgba(255, 255, 255, 0.05)", "rgba(4, 8, 14, 0.16)", "rgba(4, 8, 14, 0.34)"),
        tones("8, 12, 18", "16, 20, 28", "28, 32, 40", "255, 255, 255", "#c3c9d2", "#8a919c", "#d5dae1", "#a9b0ba"),
        {
          "--l-surface": "rgba(255, 255, 255, 0.11)",
          "--l-border": "rgba(255, 255, 255, 0.14)",
          "--l-border-strong": "rgba(255, 255, 255, 0.26)",
          "--l-modal-border": "rgba(255, 255, 255, 0.18)",
          "--l-radius": "16px",
          "--l-radius-sm": "12px",
          "--l-level-error": "#ff8a94",
          "--l-level-warning": "#ffdc6b",
          "--l-level-ok": "#79e384",
        }
      ),
    },
    {
      id: "paper",
      titleRu: "Бумага",
      titleEn: "Paper",
      hintRu: "Тёплая тёмная тетрадь",
      hintEn: "Warm dark notebook",
      swatch: ["#1e1417", "#251a1c", "#D5876D"],
      accents: PAPER_ACCENTS,
      vars: Object.assign(
        surfaces("#1e1417", "#251a1c", "rgba(30, 20, 23, 0.92)", "rgba(23, 14, 16, 0.92)", "rgba(30, 20, 23, 0.58)", "rgba(23, 14, 16, 0.78)"),
        tones("16, 10, 12", "23, 14, 16", "37, 26, 28", "224, 173, 157", "#bcaaa5", "#8f7c79", "#bcaaa5", "#8f7c79"),
        {
          "--l-text": "#eee3df",
          "--l-border": "#402a30",
          "--l-border-strong": "#5c3f46",
          "--l-modal-border": "#402a30",
          "--btn-danger-bg": "#b4545c",
          "--btn-danger-hover": "#bf5f67",
          "--btn-danger-pressed": "#9e4850",
        }
      ),
    },
  ];

  const ALL_VAR_KEYS = new Set();
  THEMES.forEach((th) => {
    Object.keys(th.vars || {}).forEach((k) => ALL_VAR_KEYS.add(k));
    (th.accents || []).forEach((ac) => Object.keys(ac.vars || {}).forEach((k) => ALL_VAR_KEYS.add(k)));
  });

  function applyTheme(rootEl, themeId, paperAccentId) {
    const theme = THEMES.find((t) => t.id === themeId) || THEMES[0];
    rootEl.setAttribute("data-theme", theme.id);
    ALL_VAR_KEYS.forEach((k) => rootEl.style.removeProperty(k));

    let vars = Object.assign({}, theme.vars || {});
    if (theme.accents) {
      const chosen = theme.accents.find((a) => a.id === paperAccentId) || theme.accents[0];
      vars = Object.assign(vars, chosen.vars);
    }
    Object.keys(vars).forEach((k) => rootEl.style.setProperty(k, vars[k]));
    return theme;
  }

  window.HLSR_THEMES = {
    THEMES,
    PAPER_ACCENTS,
    DEFAULT_THEME: "hlsr",
    applyTheme,
  };
})();
