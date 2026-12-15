// One scripted user, replayed identically in every browser. Pages are served
// by pages.mjs on a fixed loopback port, so URLs are identical everywhere.
export const PORT = 48231;
export const BASE = `http://127.0.0.1:${PORT}`;
const page = (slug, title) => ({title, url: `${BASE}/p/${slug}`});
const longTitle = 'A very long bookmark title that keeps going ' + 'and going '.repeat(90) + 'end';
const longUrl = `${BASE}/p/long?q=${'x'.repeat(6000)}&end=1`;

// Edge-case bookmarks shared by profiles.
const deepChain = (depth, leaf) => {
  let node = {title: `Level ${depth}`, children: [leaf]};
  for (let i = depth - 1; i >= 1; --i) node = {title: `Level ${i}`, children: [node]};
  return node;
};

export function scenario() {
  return {
    profiles: [
      {
        dir: 'Default', name: 'Personal',
        bookmarks: {
          bar: [
            {title: 'Daily', children: [
              page('news', 'Morning News'), page('mail', 'Mail — Inbox (3)'), page('calendar', 'Calendar'),
              {title: 'Wikipedia: Moon', url: 'https://en.wikipedia.org/wiki/Moon'},
              {title: 'Example', url: 'https://example.com/'},
            ]},
            {title: 'Dev ⚙️', children: [
              {title: 'Docs', children: [page('docs-a', 'API reference'), page('docs-b', 'Guides')]},
              deepChain(12, page('deep', 'Deepest page')),
            ]},
            {title: 'Empty folder', children: []},
            {title: '🎉 Party planning', children: [page('party', '🎂 Cake ideas 🍰'), page('venue', 'Venue ✨ shortlist')]},
            {title: 'مرحبا بالعالم', children: [page('rtl', 'صفحة عربية')]},
            {title: '日本語のフォルダ', children: [page('cjk', '東京の天気'), page('cjk2', '한국어 페이지')]},
            {title: 'Duplicates', children: [page('dup', 'Same page'), page('dup', 'Same page'), page('dup', 'Same page (renamed)')]},
            {title: 'Duplicates', children: [page('dup', 'Same page')]},
            {title: 'Special URLs', children: [
              {title: 'Bookmarklet', url: "javascript:(function(){alert('hi')})()"},
              {title: 'Settings', url: 'chrome://settings/'},
              {title: 'Blank', url: 'about:blank'},
              {title: 'Local file', url: 'file:///etc/hosts'},
              {title: 'Data URL', url: 'data:text/html,%3Ch1%3EHello%3C%2Fh1%3E'},
              {title: 'Email', url: 'mailto:someone@example.com'},
              {title: 'View source', url: 'view-source:https://example.com/'},
              {title: 'With credentials', url: 'https://user:secret@example.com/private'},
              {title: 'IDN', url: 'https://münchen.example/straße'},
              {title: 'Fragment and query', url: `${BASE}/p/frag?a=1&b=%20two#section-2`},
              {title: 'FTP', url: 'ftp://ftp.example.com/file.txt'},
            ]},
            {title: longTitle, url: page('longtitle', 'Long title').url},
            {title: 'Long URL', url: longUrl},
            {title: '', url: page('untitled', 'Untitled').url},
            {title: '  Spaces around  ', url: page('spaces', 'Spaces').url},
            {title: 'Zero​width‍joiner', url: page('zw', 'ZW').url},
            {title: 'Bookmarks bar', children: [page('fake-root', 'Folder named like a root')]},
            // Beyond the importer's field limits (4096-byte titles, 64 KB URLs).
            {title: 'Oversized', children: [
              {title: 'T'.repeat(5000), url: page('huge-title', 'Huge title').url},
              {title: 'Huge data URL', url: `data:text/plain,${'a'.repeat(70000)}`},
              {title: 'F'.repeat(5000), children: [page('under-huge-folder', 'Under a huge folder name')]},
              page('after-oversized', 'After the oversized ones'),
            ]},
          ],
          other: [
            {title: 'Read later', children: Array.from({length: 30}, (_, i) => page(`later-${i}`, `Article ${i + 1}`))},
            page('loose-1', 'Loose bookmark in Other'),
            page('loose-2', 'Another loose bookmark'),
          ],
          mobile: [page('mobile-1', 'From my phone')],
        },
        windows: [
          {
            tabs: [
              {...page('mail', 'Mail — Inbox (3)'), pinned: true},
              {...page('calendar', 'Calendar'), pinned: true},
              {...page('docs-a', 'API reference'), pinned: true},
              {...page('r1', 'Research one'), group: 'research'},
              {...page('r2', 'Research two'), group: 'research'},
              {...page('r3', 'Research three'), group: 'research'},
              {...page('u1', 'Unnamed group A'), group: 'unnamed'},
              {...page('u2', 'Unnamed group B'), group: 'unnamed'},
              {...page('hist-c', 'History C'), history: ['hist-a', 'hist-b', 'hist-c'], back: 1},
              {url: 'chrome://newtab/'},
              {url: 'chrome://settings/'},
              {url: 'data:text/html,%3Ctitle%3EData%20tab%3C%2Ftitle%3E', title: 'Data tab'},
              {...page('emoji-tab', '🚀 Launch day 🚀'), active: true},
              {url: longUrl, title: 'Long URL'},
            ],
            groups: {
              research: {title: 'Research 🔬', color: 'blue', collapsed: true},
              unnamed: {title: '', color: 'green', collapsed: false},
            },
          },
          {
            tabs: [
              {...page('w2-pin', 'Second window pin'), pinned: true},
              {...page('shop-1', 'Shopping cart'), group: 'shop'},
              {...page('shop-2', 'Wishlist'), group: 'shop'},
              {...page('w2-a', 'Window two A')},
              {...page('w2-b', 'Window two B'), discard: true},
              {...page('w2-c', 'Window two C')},
            ],
            groups: {shop: {title: 'Shopping', color: 'red', collapsed: false}},
          },
          {incognito: true, tabs: [page('secret-1', 'Private one'), page('secret-2', 'Private two')]},
          {type: 'popup', tabs: [page('popup', 'Popup window page')]},
        ],
        closedTabs: [page('closed-1', 'Closed tab')],
      },
      {
        dir: 'Profile 1', name: 'Work 💼',
        bookmarks: {
          bar: [
            {title: 'Projects', children: [page('proj-a', 'Project A board'), page('proj-b', 'Project B spec')]},
            {title: 'Work 💼', children: [page('hr', 'HR portal')]},
            page('standup', 'Standup notes'),
          ],
          other: [], mobile: [],
        },
        windows: [
          {
            tabs: [
              {...page('work-mail', 'Work mail'), pinned: true},
              {...page('work-chat', 'Team chat'), pinned: true},
              {...page('sprint-1', 'Sprint board'), group: 'sprint'},
              {...page('sprint-2', 'Sprint review'), group: 'sprint'},
              {...page('work-a', 'Work tab A'), active: true},
              {...page('work-b', 'Work tab B')},
            ],
            groups: {sprint: {title: 'Sprint 42', color: 'purple', collapsed: false}},
          },
        ],
        closedTabs: [],
      },
      // Created and named, never given any pages.
      {dir: 'Profile 2', name: '测试 · Ünïcödé', bookmarks: {bar: [], other: [], mobile: []}, windows: [{tabs: [{url: 'about:blank'}]}], closedTabs: []},
    ],
  };
}
