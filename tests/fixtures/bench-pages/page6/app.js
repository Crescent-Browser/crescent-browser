// Bench page 6: a little work at load, nothing afterwards.
document.addEventListener('DOMContentLoaded', () => {
  const paragraphs = document.querySelectorAll('article p');
  let count = 0;
  for (const p of paragraphs) count += p.textContent.split(/\s+/).length;
  document.body.dataset.words = String(count);
  document.body.classList.add('ready');
  const list = document.getElementById('toc');
  paragraphs.forEach((p, n) => {
    if (n % 4) return;
    const item = document.createElement('li');
    item.textContent = p.textContent.slice(0, 24);
    list.appendChild(item);
  });
  document.getElementById('more').addEventListener('click', () => {
    document.body.classList.toggle('expanded');
  });
});
