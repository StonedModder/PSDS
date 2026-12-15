/*
 * PSDS coverflow: pure geometry plus a small DOM view.
 *
 * Rules held here: no dynamic code evaluation, no markup injection, no remote
 * loads, and the session token only ever travels in an Authorization header.
 * Every value that comes from the API is written with textContent.
 *
 * The pure exports are imported by tests/webui/test_coverflow.py through node,
 * so they must not touch the DOM at module scope.
 */

const TOKEN_KEY = 'psds.token';
const AUTH_HEADER = 'Authorization';
const AUTH_SCHEME = 'Bearer ';
const ART_PATH = /^\/api\/art\/[A-Za-z0-9][A-Za-z0-9_-]{0,63}\.png$/;
const ID_PATTERN = /^[A-Za-z0-9][A-Za-z0-9_-]{0,63}$/;

// Keep in sync with COVERFLOW in webui/library.py (same keys, same values).
export const COVERFLOW = Object.freeze({
  spacing: 168,
  depth: 150,
  depthStep: 62,
  minDepth: -140,
  angleStep: 34,
  maxAngle: 52,
  lift: 6,
  scaleStep: 0.1,
  minScale: 0.72,
  fadeStep: 0.18,
  minOpacity: 0.18,
  dimStep: 0.14,
  minDim: 0.35,
  blurStep: 0.9,
  maxBlur: 3.6,
  visible: 4,
});

const round3 = (value) => Math.round(value * 1000) / 1000;

/** Geometry for one card: index -> transform values for the CSS 3D stage. */
export function coverflowTransform(index, selected, params = COVERFLOW) {
  const offset = Number(index) - Number(selected);
  const steps = Math.abs(offset);
  const direction = offset > 0 ? 1 : offset < 0 ? -1 : 0;
  return {
    index,
    offset: round3(offset),
    x: round3(offset * params.spacing),
    y: round3(steps * params.lift),
    z: round3(Math.max(params.minDepth, params.depth - steps * params.depthStep)),
    rotateY: round3(Math.min(params.maxAngle, steps * params.angleStep) * -direction),
    scale: round3(Math.max(params.minScale, 1 - steps * params.scaleStep)),
    opacity: round3(Math.max(params.minOpacity, 1 - steps * params.fadeStep)),
    dim: round3(Math.max(params.minDim, 1 - steps * params.dimStep)),
    blur: round3(Math.min(params.maxBlur, steps * params.blurStep)),
    hidden: steps > params.visible,
    zIndex: Math.floor(1000 - steps * 10 + 0.5),
  };
}

/** CSS transform string for one geometry result. */
export function transformCss(t) {
  return `translate3d(${t.x}px, ${t.y}px, ${t.z}px) rotateY(${t.rotateY}deg) scale(${t.scale})`;
}

/** CSS filter string: blur for distance, brightness for dimming. */
export function filterCss(t) {
  return `blur(${t.blur}px) brightness(${t.dim})`;
}

/** Clamp a card position into range. Empty library keeps index 0. */
export function clampIndex(index, count) {
  const total = Number(count);
  if (!Number.isFinite(total) || total <= 0) return 0;
  const max = Math.floor(total) - 1;
  const value = Math.round(Number(index));
  if (!Number.isFinite(value)) return 0;
  return Math.min(max, Math.max(0, value));
}

/** Step the selection by one card, clamped at both ends (no wrap-around). */
export function nextIndex(index, delta, count) {
  return clampIndex(clampIndex(index, count) + Number(delta || 0), count);
}

/** Pointer drag distance -> snapped card index. Drag right goes back. */
export function dragToIndex(startIndex, dx, count, params = COVERFLOW) {
  const step = params.spacing;
  const moved = Number(dx) / step;
  if (!Number.isFinite(moved)) return clampIndex(startIndex, count);
  return clampIndex(Number(startIndex) - moved, count);
}

/** Art paths come from the API, so re-check the shape before fetching. */
export function isSafeArtPath(path) {
  return typeof path === 'string' && ART_PATH.test(path);
}

/** Only accept ids that can name a file inside state_dir/art/. */
export function isSafeId(value) {
  return typeof value === 'string' && ID_PATTERN.test(value);
}

/** Normalise one /api/library row; returns null when the row is unusable. */
export function normalizeGame(row) {
  if (!row || typeof row !== 'object') return null;
  const id = row.id;
  if (!isSafeId(id)) return null;
  if (!isSafeArtPath(row.art_url)) return null;
  const title = typeof row.title === 'string' && row.title.trim() ? row.title.trim() : id;
  return { id, title, art_url: row.art_url };
}

function readToken() {
  try {
    return window.sessionStorage.getItem(TOKEN_KEY) || '';
  } catch (error) {
    return '';
  }
}

function saveToken(value) {
  try {
    window.sessionStorage.setItem(TOKEN_KEY, value);
  } catch (error) {
    /* Private mode: the token only lives in this page instance. */
  }
}

function dropToken() {
  try {
    window.sessionStorage.removeItem(TOKEN_KEY);
  } catch (error) {
    /* Nothing stored. */
  }
}

function boot() {
  const rail = document.getElementById('rail');
  const listbox = document.getElementById('coverflow');
  const titleNode = document.getElementById('selected-title');
  const statusNode = document.getElementById('status-line');
  const emptyNode = document.getElementById('empty-state');
  const gate = document.getElementById('gate');
  const form = document.getElementById('token-form');
  const input = document.getElementById('token');
  const gateError = document.getElementById('gate-error');
  if (!rail || !listbox || !titleNode || !statusNode || !gate || !form || !input) return;

  const state = {
    token: readToken(),
    games: [],
    cards: [],
    objectUrls: [],
    selected: 0,
    drag: null,
  };

  function setStatus(text) {
    statusNode.textContent = text;
  }

  function setGateMessage(text) {
    if (gateError) gateError.textContent = text;
  }

  function showGate(message) {
    gate.hidden = false;
    setGateMessage(message || '');
    input.focus();
  }

  function hideGate() {
    gate.hidden = true;
    setGateMessage('');
  }

  async function apiGet(path) {
    const response = await fetch(path, {
      method: 'GET',
      headers: {
        [AUTH_HEADER]: AUTH_SCHEME + state.token,
        Accept: 'application/json',
      },
      credentials: 'same-origin',
      cache: 'no-store',
      redirect: 'error',
    });
    if (response.status === 401) {
      state.token = '';
      dropToken();
      return { unauthorized: true };
    }
    if (!response.ok) throw new Error(`GET ${path} failed`);
    return response.json();
  }

  async function fetchArt(path) {
    if (!isSafeArtPath(path)) return '';
    const response = await fetch(path, {
      method: 'GET',
      headers: { [AUTH_HEADER]: AUTH_SCHEME + state.token },
      credentials: 'same-origin',
      cache: 'no-store',
      redirect: 'error',
    });
    if (!response.ok) return '';
    const blob = await response.blob();
    if (!blob || blob.size === 0) return '';
    return URL.createObjectURL(blob);
  }

  function clearObjectUrls() {
    for (const url of state.objectUrls) {
      try {
        URL.revokeObjectURL(url);
      } catch (error) {
        /* Already gone. */
      }
    }
    state.objectUrls = [];
  }

  function paint(position) {
    state.cards.forEach((card, index) => {
      const t = coverflowTransform(index, position);
      card.style.transform = transformCss(t);
      card.style.opacity = String(t.opacity);
      card.style.filter = filterCss(t);
      card.style.zIndex = String(t.zIndex);
      card.style.visibility = t.hidden ? 'hidden' : 'visible';
      card.setAttribute('aria-hidden', t.hidden ? 'true' : 'false');
    });
  }

  function renderSelection() {
    const game = state.games[state.selected];
    titleNode.textContent = game ? game.title : 'Choose a game.';
    state.cards.forEach((card, index) => {
      card.setAttribute('aria-selected', index === state.selected ? 'true' : 'false');
      card.tabIndex = index === state.selected ? 0 : -1;
    });
    if (state.cards[state.selected]) {
      listbox.setAttribute('aria-activedescendant', state.cards[state.selected].id);
    } else {
      listbox.setAttribute('aria-activedescendant', '');
    }
  }

  function select(index, { announce = true } = {}) {
    state.selected = clampIndex(index, state.cards.length);
    paint(state.selected);
    renderSelection();
    if (announce) {
      const game = state.games[state.selected];
      setStatus(game ? `Selected ${game.title}` : 'No games');
    }
  }

  function choose() {
    const game = state.games[state.selected];
    if (!game) return;
    setStatus(`Selected ${game.title}`);
    document.dispatchEvent(new CustomEvent('coverflow-select', {
      detail: { id: game.id, title: game.title },
    }));
  }

  function buildCards(games) {
    clearObjectUrls();
    rail.textContent = '';
    state.cards = games.map((game, index) => {
      const card = document.createElement('article');
      card.className = 'card';
      card.id = `card-${index}`;
      card.setAttribute('role', 'option');
      card.setAttribute('aria-selected', 'false');
      card.setAttribute('aria-label', game.title);
      card.dataset.id = game.id;

      const art = document.createElement('img');
      art.className = 'card-art';
      art.alt = '';
      art.decoding = 'async';
      art.draggable = false;

      const label = document.createElement('span');
      label.className = 'card-title';
      label.textContent = game.title;

      card.append(art, label);
      card.addEventListener('click', () => select(index));
      rail.append(card);
      return card;
    });
  }

  function loadArt(games) {
    games.forEach((game, index) => {
      fetchArt(game.art_url).then((url) => {
        if (!url) return;
        state.objectUrls.push(url);
        const card = state.cards[index];
        const art = card && card.querySelector('img');
        if (art) art.src = url;
      }).catch(() => {
        /* The placeholder gradient stays visible. */
      });
    });
  }

  async function refresh() {
    setStatus('Connecting…');
    if (!state.token) {
      showGate('');
      return;
    }
    let status;
    try {
      status = await apiGet('/api/status');
    } catch (error) {
      showGate('Cannot reach the local service.');
      return;
    }
    if (status.unauthorized) {
      showGate('Token rejected. Read the token file again.');
      return;
    }
    hideGate();
    setStatus(`${status.jobs} builds · ${status.pads} pads · ${status.uploads} uploads`);

    let library;
    try {
      library = await apiGet('/api/library');
    } catch (error) {
      setStatus('Library unavailable.');
      return;
    }
    if (library.unauthorized) {
      showGate('Token rejected. Read the token file again.');
      return;
    }
    const rows = Array.isArray(library.games) ? library.games : [];
    state.games = rows.map(normalizeGame).filter((game) => game !== null);
    buildCards(state.games);
    if (emptyNode) emptyNode.hidden = state.games.length > 0;
    select(0, { announce: false });
    loadArt(state.games);
    setStatus(`${state.games.length} games · ${status.jobs} builds`);
    if (state.games.length > 0) listbox.focus();
  }

  function finishDrag(event, cancelled) {
    const drag = state.drag;
    if (!drag) return;
    if (event && event.pointerId !== drag.pointerId) return;
    state.drag = null;
    listbox.classList.remove('dragging');
    if (listbox.hasPointerCapture && listbox.hasPointerCapture(drag.pointerId)) {
      listbox.releasePointerCapture(drag.pointerId);
    }
    const dx = event ? event.clientX - drag.startX : 0;
    const target = cancelled ? drag.startIndex : dragToIndex(drag.startIndex, dx, state.cards.length);
    select(target);
  }

  listbox.addEventListener('pointerdown', (event) => {
    if (event.button !== 0 || state.cards.length === 0) return;
    state.drag = { pointerId: event.pointerId, startX: event.clientX, startIndex: state.selected };
    listbox.classList.add('dragging');
    if (listbox.setPointerCapture) {
      try {
        listbox.setPointerCapture(event.pointerId);
      } catch (error) {
        /* Capture is a nicety; drag still works without it. */
      }
    }
    setStatus('Release to choose');
  });

  listbox.addEventListener('pointermove', (event) => {
    const drag = state.drag;
    if (!drag || event.pointerId !== drag.pointerId) return;
    const dx = event.clientX - drag.startX;
    paint(drag.startIndex - dx / COVERFLOW.spacing);
  });

  listbox.addEventListener('pointerup', (event) => finishDrag(event, false));
  listbox.addEventListener('pointercancel', (event) => finishDrag(event, true));
  listbox.addEventListener('lostpointercapture', (event) => {
    if (state.drag && event.pointerId === state.drag.pointerId) finishDrag(event, false);
  });

  document.addEventListener('keydown', (event) => {
    const target = event.target;
    if (target && (target.tagName === 'INPUT' || target.tagName === 'TEXTAREA')) return;
    switch (event.key) {
      case 'ArrowLeft':
      case 'ArrowUp':
        select(nextIndex(state.selected, -1, state.cards.length));
        break;
      case 'ArrowRight':
      case 'ArrowDown':
        select(nextIndex(state.selected, 1, state.cards.length));
        break;
      case 'Home':
        select(0);
        break;
      case 'End':
        select(state.cards.length - 1);
        break;
      case 'Enter':
        choose();
        break;
      default:
        return;
    }
    event.preventDefault();
  });

  window.addEventListener('resize', () => paint(state.selected));

  form.addEventListener('submit', (event) => {
    event.preventDefault();
    const value = input.value.trim();
    if (!value) {
      setGateMessage('Paste the token from auth.token.');
      return;
    }
    state.token = value;
    saveToken(value);
    input.value = '';
    refresh();
  });

  refresh();
}

if (typeof document !== 'undefined') {
  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', boot, { once: true });
  } else {
    boot();
  }
}
