const lookup = document.querySelector('#lookup');
const hits = document.querySelector('#hits');
const fold = s => s.toLowerCase();
const libraries = Array.from(document.querySelectorAll('.library'), lib => ({
  el: lib,
  label: fold(lib.querySelector('h2').textContent + ' ' + lib.querySelector('.format').textContent),
  families: Array.from(lib.querySelectorAll('.family'), f => ({
    el: f,
    label: fold(f.querySelector('h3').textContent + ' ' + f.querySelector('code').textContent),
    source: fold(f.querySelector('.raw pre').textContent),
    entries: Array.from(f.querySelectorAll('.entry'), e => ({el:e, text:fold(e.textContent)}))
  }))
}));
const abi = Array.from(document.querySelectorAll('#definitions details'), el => ({el, text:fold(el.textContent)}));
function filter() {
  const q = fold(lookup.value.trim());
  let count = 0, headers = 0;
  for (const lib of libraries) {
    let any = false;
    for (const family of lib.families) {
      const all = !q || lib.label.includes(q) || family.label.includes(q);
      let matched = false;
      for (const entry of family.entries) {
        const show = all || entry.text.includes(q);
        entry.el.hidden = !show;
        if (show) { count++; matched = true; }
      }
      const show = all || matched || family.source.includes(q);
      family.el.hidden = !show;
      if (show) { any = true; headers++; }
    }
    lib.el.hidden = !any;
  }
  let abiShown = 0;
  for (const item of abi) {
    item.el.hidden = !!q && !item.text.includes(q);
    if (!item.el.hidden) abiShown++;
  }
  document.querySelector('#definitions').hidden = !abiShown;
  document.querySelector('#index').hidden = !!q;
  hits.textContent = q ? count + ' matching entries · ' + (headers + abiShown) + ' matching header groups' : '';
}
function clearSearch() { if (lookup.value) { lookup.value = ''; filter(); } }
lookup.addEventListener('input', filter);
document.querySelector('nav').addEventListener('click', ev => { if (ev.target.closest('a[href^="#"]')) clearSearch(); });
window.addEventListener('hashchange', () => {
  const target = document.getElementById(location.hash.slice(1));
  if (target && target.closest('[hidden]')) { clearSearch(); target.scrollIntoView(); }
});
if (window.matchMedia('(max-width:780px)').matches) document.querySelector('#navigation').open = false;
