// CUA run_script body. Exact QA57 fixture windows; refresh IDs before rerunning.
const cases = [];
for (const [windowId, profile] of [[7661,'A'],[7670,'B'],[7703,'C']]) {
  const app = await cua.getApp({pid:24968, windowId});
  let state = await app.getState({query:'Back to Browser', include_screenshot:false});
  if ((state.tree_markdown || '').includes('Back to Browser')) {
    await app.click({role:'button', name:'Archived Tabs'});
  } else {
    await app.click({role:'button', name:'Library'});
  }
  const archive = (await app.getState({query:'Restore:', include_screenshot:false})).tree_markdown || '';
  const foreign = [...archive.matchAll(/AXButton "Restore: Profile ([ABC])/g)].filter(m => m[1] !== profile);
  if (foreign.length) throw Error('Foreign archive entry in Profile '+profile);
  await app.click({role:'button', name:'Downloads'});
  const downloads = (await app.getState({query:'Profile ', include_screenshot:false})).tree_markdown || '';
  if ([...downloads.matchAll(/AXButton "Profile ([ABC]) (?:Notes|Slow)/g)].some(m => m[1] !== profile)) {
    throw Error('Foreign download row in Profile '+profile);
  }
  if (profile === 'B' && /AXButton "Profile B Notes/.test(downloads)) throw Error('Removed history returned');
  if (/AXButton "Profile C Slow/.test(downloads)) throw Error('Cancelled transfer returned');
  await app.click({role:'button', name:'Media'});
  const media = (await app.getState({query:'Crescent Grid', include_screenshot:false})).tree_markdown || '';
  const imageCount = (media.match(/AXButton "Crescent Grid/g) || []).length;
  if (profile === 'A' ? imageCount !== 2 : imageCount !== 0) throw Error('Incorrect media isolation in '+profile);
  await app.click({role:'button', name:'Spaces'});
  const spaces = (await app.getState({query:'C Focus', include_screenshot:false})).tree_markdown || '';
  if (!spaces.includes('Choose Space Icon: C Focus')) throw Error('Loaded peer Space missing in '+profile);
  // The driver excludes non-actionable disabled controls from its actionable
  // elements array; verify their rendered accessibility rows instead.
  const disabled = await app.getState({include_screenshot:false,max_elements:200});
  for (const name of ['Easels','Boosts']) {
    const line=(disabled.tree_markdown || '').split('\n').find(line=>line.includes('AXButton "'+name+'"'));
    if (!line || line.includes('actions=')) throw Error(name+' unexpectedly enabled');
  }
  await app.click({role:'button', name:'Back to Browser'});
  cases.push({profile, archiveIsolation:true, downloadIsolation:true, imageCount, peerSpaceVisible:true, deferredEditorsDisabled:true});
}
return {pass:true, build:'QA57', cases};
