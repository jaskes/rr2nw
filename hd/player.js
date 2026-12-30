const video = document.querySelector('video');
const scenes = Array.from(document.querySelectorAll('nav a'));
const share = document.querySelector('button');
const chapter = () => scenes.find(a => a.hash === location.hash);
function go(a, play) {
  if (!a) return;
  const time = Number(a.dataset.at) / 15;
  video.currentTime = time;
  if (play) {
    video.play().catch(() => {});
    if (video.getBoundingClientRect().top < 0) video.scrollIntoView({block:'center'});
  }
}
if (video.readyState >= 1) go(chapter(), false);
else video.addEventListener('loadedmetadata', () => go(chapter(), false), {once:true});
window.addEventListener('hashchange', () => go(chapter() || scenes[0], false));
scenes.forEach(a => a.addEventListener('click', e => {
  if (e.ctrlKey || e.metaKey || e.shiftKey || e.altKey) return;
  e.preventDefault();
  history.replaceState(null, '', a.hash);
  go(a, true);
}));
let current = scenes[0];
video.addEventListener('timeupdate', () => {
  const now = video.currentTime * 15 + .001;
  const chosen = scenes.reduce((previous, a) => Number(a.dataset.at) <= now ? a : previous, scenes[0]);
  if (current === chosen) return;
  current.removeAttribute('aria-current');
  current = chosen;
  current.setAttribute('aria-current', 'true');
});
if (navigator.clipboard?.writeText) {
  share.hidden = false;
  share.addEventListener('click', async () => {
    const url = new URL(location.href);
    url.hash = '';
    try {
      await navigator.clipboard.writeText(url.href);
      share.textContent = 'Ссылка скопирована';
      setTimeout(() => { share.textContent = 'Скопировать ссылку'; }, 2200);
    } catch { window.prompt('Ссылка на видео', url.href); }
  });
}
