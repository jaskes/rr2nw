const video = document.querySelector('video');
const scenes = Array.from(document.querySelectorAll('nav a'));
const share = document.querySelector('button');
const chapter = () => scenes.find(a => a.hash === location.hash);
function go(a, play) {
  if (!a) return;
  pending = null;
  const time = Number(a.dataset.at) / 15;
  video.currentTime = time;
  if (play) {
    video.play().catch(() => {});
    if (video.getBoundingClientRect().top < 0) video.scrollIntoView({block:'center'});
  }
}
// The first frames are often dark. Keep the scene poster until the viewer presses play.
let current = scenes[0];
let pending = chapter();
function highlight(a) {
  if (current === a) return;
  current.removeAttribute('aria-current');
  current = a;
  current.setAttribute('aria-current', 'true');
}
if (pending) {
  highlight(pending);
  if (pending !== scenes[0]) video.poster = 'posters/' + pending.hash.slice(1) + '.jpg';
}
video.addEventListener('play', () => {
  const start = pending;
  pending = null;
  if (start && start !== scenes[0]) go(start, false);
}, {once:true});
video.addEventListener('seeking', () => { pending = null; });
window.addEventListener('hashchange', () => go(chapter() || scenes[0], false));
scenes.forEach(a => a.addEventListener('click', e => {
  if (e.ctrlKey || e.metaKey || e.shiftKey || e.altKey) return;
  e.preventDefault();
  history.replaceState(null, '', a.hash);
  go(a, true);
}));
video.addEventListener('timeupdate', () => {
  if (pending) return;
  const now = video.currentTime * 15 + .001;
  const chosen = scenes.reduce((previous, a) => Number(a.dataset.at) <= now ? a : previous, scenes[0]);
  highlight(chosen);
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
