chrome.storage.local.set({probe: 'persisted'}, () => {
  chrome.storage.local.get('probe', ({probe}) => {
    if (probe === 'persisted' && chrome.runtime.id) {
      document.title = 'Crescent Extension Test Passed';
      document.body.dataset.crescentExtension = chrome.runtime.id;
    }
  });
});
