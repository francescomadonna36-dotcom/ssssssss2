(function () {
  const $ = (s) => document.querySelector(s);
  const el = (tag, attrs = {}, kids = []) => {
    const n = document.createElement(tag);
    for (const [k, v] of Object.entries(attrs)) {
      if (k === 'text') n.textContent = v; else if (k.startsWith('on')) n.addEventListener(k.slice(2), v); else n.setAttribute(k, v);
    }
    kids.forEach((c) => n.appendChild(c));
    return n;
  };

  // Mobile menu
  const menuBtn = $('[data-menu-btn]'), menu = $('[data-menu]');
  menuBtn.addEventListener('click', () => {
    const open = menu.classList.toggle('open');
    menuBtn.setAttribute('aria-expanded', open);
  });
  menu.addEventListener('click', (e) => { if (e.target.tagName === 'A') menu.classList.remove('open'); });

  // Hero video pause
  const video = $('[data-video]'), vbtn = $('[data-video-btn]');
  if (vbtn) vbtn.addEventListener('click', () => {
    if (video.paused) { video.play(); vbtn.textContent = '❚❚'; vbtn.setAttribute('aria-label', 'Pause video'); }
    else { video.pause(); vbtn.textContent = '▶'; vbtn.setAttribute('aria-label', 'Play video'); }
  });

  // Full-screen viewer: open(list, index) where list = [{src, cap}]
  const lb = $('[data-lightbox]');
  if (lb) {
  const lbImg = $('[data-lb-img]'), lbCap = $('[data-lb-cap]');
  const lbPrev = $('[data-lb-prev]'), lbNext = $('[data-lb-next]');
  let lbList = [], lbIdx = 0;
  function lbShow() {
    const it = lbList[lbIdx];
    lbImg.src = it.src; lbImg.alt = it.cap; lbCap.textContent = it.cap;
    lbPrev.hidden = lbNext.hidden = lbList.length < 2;
  }
  function openViewer(list, idx) {
    lbList = list; lbIdx = idx || 0; lbShow();
    if (!lb.open) lb.showModal();
  }
  const lbStep = (d) => { if (lbList.length > 1) { lbIdx = (lbIdx + d + lbList.length) % lbList.length; lbShow(); } };
  lbPrev.addEventListener('click', () => lbStep(-1));
  lbNext.addEventListener('click', () => lbStep(1));
  $('[data-lb-close]').addEventListener('click', () => lb.close());
  $('[data-lb-full]').addEventListener('click', () => {
    if (document.fullscreenElement) document.exitFullscreen();
    else if (lb.requestFullscreen) lb.requestFullscreen().catch(() => {});
  });
  lb.addEventListener('click', (e) => { if (e.target === lb) lb.close(); });
  lb.addEventListener('keydown', (e) => { if (e.key === 'ArrowLeft') lbStep(-1); if (e.key === 'ArrowRight') lbStep(1); });
  lb.addEventListener('close', () => { if (document.fullscreenElement) document.exitFullscreen(); lbImg.removeAttribute('src'); });

  window.__openViewer = openViewer;
  }

  // Adds a "Full screen" button to a big preview. getList returns [{src, cap}], getIdx the current index.
  function addZoom(big, imgEl, getList, getIdx) {
    const open = () => window.__openViewer(getList(), getIdx());
    big.appendChild(el('button', { class: 'big-zoom', 'aria-label': 'Open image full screen', onclick: open }, [el('span', { text: '⤢' }), el('span', { text: 'Full screen' })]));
    imgEl.addEventListener('click', open);
  }

  // Skins preview: Clouds / Weapons / Character / Vehicles
  const stage = $('[data-stage]');
  if (stage) {
  const tabsBox = $('[data-tabs]');
  const picker = $('[data-picker]'), pickerTitle = $('[data-picker-title]');
  const img = (src, alt = '', cls) => el('img', Object.assign({ src: MEDIA + src, alt, decoding: 'async' }, cls ? { class: cls } : {}));

  // Flatten weapon families into models: KL-545 Mk1 etc.
  const weaponModels = [];
  WEAPONS.forEach(([fam, marks, paints]) => marks.forEach((m) => {
    const name = fam + ' Mk' + m;
    const slug = name.toLowerCase().replace(/[ .]/g, '-');
    const icon = 'weapon-models/' + slug + '.webp';
    weaponModels.push({
      name, icon,
      variants: [['Original', icon, null, true]].concat(paints.map(([n, f, unlock]) =>
        [n, 'weapon-models/finishes/weaponskinviewdescriptions-' + f + '.png', unlock || null, false])),
    });
  }));

  const VIDEOS = window.VIDEOS || [];
  const TABS = [
    { id: 'videos', name: 'Videos', title: 'Watch ROB RUN gameplay.', count: VIDEOS.length },
    { id: 'clouds', name: 'Clouds', title: 'Choose any sky color.', count: CLOUDS.length },
    { id: 'weapons', name: 'Weapons', title: 'Browse all firearms from ROB RUN.', count: weaponModels.length },
    { id: 'character', name: 'Character', title: 'Pick an outfit to preview.', count: CHARACTERS.length },
    { id: 'vehicles', name: 'Vehicles', title: 'Pick a vehicle, then a paint.', count: VEHICLES.length },
  ];
  const state = { tab: 0, pick: { videos: 0, clouds: 0, weapons: weaponModels.findIndex((w) => w.name === 'KL-545 Mk1'), character: 0, vehicles: 0 }, variant: {} };

  function selectList(container, idx) {
    container.querySelectorAll(':scope > button').forEach((b, i) => b.setAttribute('aria-pressed', i === idx));
  }

  function renderTabs() {
    tabsBox.replaceChildren(...TABS.map((t, i) => el('button', {
      class: 'tab', role: 'tab', 'aria-selected': i === state.tab, text: t.name,
      onclick: () => { state.tab = i; renderSkins(); },
    })));
  }

  function renderPicker() {
    const t = TABS[state.tab];
    pickerTitle.textContent = t.title + ' ' + t.count + ' items.';
    picker.className = 'picker-list picker-' + t.id;
    let items;
    if (t.id === 'videos') items = VIDEOS.map(([n, , poster]) => [n, poster, 'video', true]);
    if (t.id === 'clouds') items = CLOUDS.map(([n, src]) => [n, src, 'cover']);
    if (t.id === 'weapons') items = weaponModels.map((w) => [w.name, w.icon]);
    if (t.id === 'character') items = CHARACTERS.map(([n, s, q]) => [n, 'characters/' + s + '.png' + (q || ''), 'char']);
    if (t.id === 'vehicles') items = VEHICLES.map(([n, icon]) => [n, icon]);
    picker.replaceChildren(...items.map(([n, src, kind, local], i) => el('button', {
      class: 'pick' + (kind ? ' pick-' + kind : ''), 'aria-pressed': i === state.pick[t.id],
      onclick: () => { state.pick[t.id] = i; selectList(picker, i); renderStage(); },
    }, [el('span', { class: 'pick-img' }, [el('img', { src: (local ? '' : MEDIA) + src, alt: '', loading: 'lazy', decoding: 'async' })]), el('span', { class: 'pick-name', text: n })])));
    const on = picker.children[state.pick[t.id]];
    if (on) on.scrollIntoView({ block: 'nearest', inline: 'nearest' });
  }

  function variantGrid(key, variants, kind, onPick) {
    const cur = state.variant[key] || 0;
    const grid = el('div', { class: 'variants variants-' + kind });
    variants.forEach((v, i) => grid.appendChild(el('button', {
      class: 'variant', 'aria-pressed': i === cur,
      onclick: () => { state.variant[key] = i; selectList(grid, i); onPick(i); },
    }, [el('span', { class: 'variant-img' }, [img(v[1])]), el('span', { class: 'variant-name', text: v[0] })])));
    return grid;
  }

  function renderStage() {
    const t = TABS[state.tab].id, i = state.pick[t];
    const caption = el('p', { class: 'stage-caption' });
    if (t === 'videos') {
      if (!VIDEOS.length) { stage.replaceChildren(el('p', { class: 'stage-caption', text: 'No videos yet.' })); return; }
      const [n, src, poster] = VIDEOS[i];
      caption.textContent = n;
      const v = el('video', { class: 'stage-video', src, poster, controls: '', playsinline: '', preload: 'metadata' });
      stage.replaceChildren(el('div', { class: 'big big-video' }, [v]), caption);
      return;
    }
    if (t === 'clouds') {
      const [n, src] = CLOUDS[i];
      caption.textContent = 'Clouds · ' + n;
      const im = img(src, 'Clouds · ' + n), big = el('div', { class: 'big big-photo' }, [im]);
      addZoom(big, im, () => CLOUDS.map(([cn, cs]) => ({ src: MEDIA + cs, cap: 'Clouds · ' + cn })), () => state.pick.clouds);
      stage.replaceChildren(big, caption);
    }
    if (t === 'character') {
      const [n, s] = CHARACTERS[i];
      const full = 'characters/' + s + '-realistic.png';
      caption.replaceChildren(document.createTextNode('Character · ' + n + ' '), el('a', { href: MEDIA + full, target: '_blank', rel: 'noopener', text: 'Full size ↗' }));
      const im = img(full, 'Character · ' + n), big = el('div', { class: 'big big-character' }, [im]);
      addZoom(big, im, () => CHARACTERS.map(([cn, cs]) => ({ src: MEDIA + 'characters/' + cs + '-realistic.png', cap: 'Character · ' + cn })), () => state.pick.character);
      stage.replaceChildren(big, caption);
    }
    if (t === 'weapons') {
      const w = weaponModels[i];
      const key = 'w:' + w.name;
      const head = el('div', { class: 'stage-head' }, [el('h3', { text: w.name })]);
      const bigImg = img(w.variants[0][1], '');
      const big = el('div', { class: 'big big-weapon' }, [bigImg]);
      const note = el('span', { class: 'unlock' });
      const show = (k) => {
        const v = w.variants[k];
        bigImg.src = MEDIA + v[1];
        bigImg.alt = w.name + ' · ' + v[0];
        big.classList.toggle('is-original', v[3]);
        caption.textContent = w.name + ' · ' + v[0];
        note.textContent = v[2] || '';
        note.hidden = !v[2];
      };
      addZoom(big, bigImg, () => w.variants.map((v) => ({ src: MEDIA + v[1], cap: w.name + ' · ' + v[0] })), () => state.variant[key] || 0);
      stage.replaceChildren(head, variantGrid(key, w.variants, 'weapon', show), big, el('div', { class: 'stage-foot' }, [caption, note]));
      show(state.variant[key] || 0);
    }
    if (t === 'vehicles') {
      const [name, , skins] = VEHICLES[i];
      const key = 'v:' + name;
      const bigImg = el('img', { alt: '', decoding: 'async' });
      const vName = el('span', { class: 'veh-name' }), vRarity = el('span', { class: 'veh-rarity' });
      const big = el('div', { class: 'big big-vehicle' }, [bigImg, el('div', { class: 'veh-label' }, [vName, vRarity])]);
      const show = (k) => {
        const [n, thumb, hd, rarity] = skins[k];
        const r = rarity || 'Uncommon';
        bigImg.src = MEDIA + (hd || thumb);
        bigImg.alt = name + ' · ' + n + ' · ' + r;
        vName.textContent = n;
        vRarity.textContent = r;
        big.dataset.rarity = r;
        caption.textContent = name + ' · ' + n;
      };
      addZoom(big, bigImg, () => skins.map(([sn, th, hd]) => ({ src: MEDIA + (hd || th), cap: name + ' · ' + sn })), () => state.variant[key] || 0);
      stage.replaceChildren(el('div', { class: 'stage-head' }, [el('h3', { text: name })]), variantGrid(key, skins, 'vehicle', show), big, caption);
      show(state.variant[key] || 0);
    }
  }

  function renderSkins() { renderTabs(); renderPicker(); renderStage(); }
  renderSkins();
  }

  // Gallery
  const filtersBox = $('[data-filters]'), gallery = $('[data-gallery]'), count = $('[data-count]');
  if (gallery) {
  const FILTERS = ['All', 'GIFs', 'Official website', 'Steam'];
  let filter = 'All';
  function renderGallery() {
    filtersBox.replaceChildren(...FILTERS.map((f) => el('button', {
      class: 'tab', 'aria-selected': f === filter, text: f, onclick: () => { filter = f; renderGallery(); },
    })));
    const vis = GALLERY.filter((g) => filter === 'All' || g[3] === filter);
    count.textContent = 'Showing ' + vis.length + ' of ' + GALLERY.length;
    const views = vis.map(([t, src, file]) => ({ src: MEDIA + file, cap: t + ' · ' + src }));
    gallery.replaceChildren(...vis.map(([t, src, file, kind, alt], i) => {
      const imgBox = el('button', { class: 'shot-img', 'aria-label': 'Open ' + t + ' full screen', onclick: () => window.__openViewer(views, i) }, [el('img', { src: MEDIA + file, alt, loading: 'lazy' })]);
      if (kind === 'GIFs') imgBox.appendChild(el('span', { class: 'gif', text: 'GIF' }));
      return el('figure', { class: 'shot' }, [imgBox, el('figcaption', {}, [el('b', { text: t }), el('span', { text: src })])]);
    }));
  }
  renderGallery();
  }

  // Requirements
  const reqBtn = $('[data-req-btn]'), req = $('[data-req]');
  if (reqBtn) reqBtn.addEventListener('click', () => {
    req.hidden = !req.hidden;
    reqBtn.setAttribute('aria-expanded', !req.hidden);
    reqBtn.textContent = req.hidden ? 'Check minimum requirements ↓' : 'Hide minimum requirements ↑';
  });
})();

