let referenceSequence=0;
let macEvaluationWait;
async function writeObserverRequest(value) {
  for(let attempt=0;;++attempt) {
    try {
      await reaper.fs.writeText('sdk-observe-window.txt',value,{overwrite:true});
      return;
    } catch(error) {
      if(error.code!=='FILE_IO' || attempt===5) throw error;
      await new Promise(resolve=>setTimeout(resolve,35));
    }
  }
}
export async function observerValue(operation,until) {
  const tag=operation+' '+(++referenceSequence);
  try {
    await writeObserverRequest(tag);
    return await until(async()=>{
      const [seen,,value]=(await reaper.fs.readText('sdk-window-events.txt').catch(()=>'')).trim().split(/\r?\n/);
      return seen===tag ? value : undefined;
    },value=>value!==undefined,'native observer sample '+operation,operation==='probe-audit-preview track-ex-borrowed-deep'?1200:80);
  } finally { await writeObserverRequest(''); }
}
export async function macFixtureClick(region,until) {
  const request=await observerValue('probe-mac-click '+region,until);
  if(!request.startsWith('queued ')) return request;
  const [,sequence]=request.split(' ');
  return until(async()=>{
    const [completed,result]=(await reaper.fs.readText('sdk-foreground-click.reply').catch(()=>'' )).trim().split(/\r?\n/);
    return completed===sequence ? result : undefined;
  },Boolean,'system click '+region);
}
async function cppReference(operation,until,delay) {
  const request='sdk-observe-window.txt';
  const tag='reference '+operation+' '+(++referenceSequence);
  const read=async()=>{
    const [seen,counts,status]=(await reaper.fs.readText('sdk-window-events.txt').catch(()=>'')).trim().split(/\r?\n/);
    if(seen!==tag || !counts || !status) return null;
    const [windows,paint,layout]=counts.split(/\s+/).map(Number);
    return {status,windows,paint,layout};
  };
  try {
    await reaper.fs.writeText(request,tag,{overwrite:true});
    const result=await until(read,Boolean,'C++ reference acknowledgement '+operation);
    if(result.status!=='called') throw Error('C++ reference unavailable: '+operation);
    if(operation==='midi' || operation.startsWith('dock-own-refresh ')) {
      await delay(250);
      return await read() || result;
    }
    return result;
  } finally { await reaper.fs.writeText(request,'',{overwrite:true}); }
}

export async function waitForMacEvaluation(delay) {
  if(!macEvaluationWait) macEvaluationWait=(async()=>{
    for(let i=0;i<40;++i) {
      const state=await reaper.fs.readText('sdk-swell-ui.json').then(JSON.parse,()=>null);
      if(state && !state.windows.some(window=>window.title.startsWith('About REAPER'))) return true;
      await delay(240);
    }
    return false;
  })();
  return macEvaluationWait;
}

export async function remainingCases(objects, helpers) {
  const {track,target,take,stop}=objects;
  const {probe,native,check,near,same,until,blocked}=helpers;
  for (const [name,object,category,key,sample] of [
    ['CSurf_OnRecvPanChange',target,-1,'D_PAN',-.3],
    ['CSurf_OnRecvVolumeChange',target,-1,'D_VOL',.6],
    ['CSurf_OnSendPanChange',track,0,'D_PAN',.4],
    ['CSurf_OnSendVolumeChange',track,0,'D_VOL',.7],
  ]) {
    await probe(name,[name],'Reads the changed send property from both endpoints of the native route.',async sdk=>{
      const before=await native('GetTrackSendInfo_Value',object,category,0,key);
      try {
        near(await sdk(name,object,0,sample,false),sample,'control surface result');
        for (const [endpoint,side] of [[track,0],[target,-1]]) {
          near(await native('GetTrackSendInfo_Value',endpoint,side,0,key),sample,'route property');
        }
        return {property:key,before,after:sample};
      } finally { await native('SetTrackSendInfo_Value',object,category,0,key,before); }
    });
  }
  await probe('CSurf_OnFXChange',['CSurf_OnFXChange'],'Toggles the track FX chain and reads its host bypass flag.',async sdk=>{
    const prior=await native('GetMediaTrackInfo_Value',track,'I_FXEN');
    try {
      for (const enable of [0,1]) {
        await sdk('CSurf_OnFXChange',track,enable);
        same(await native('GetMediaTrackInfo_Value',track,'I_FXEN'),enable,'track FX enable');
      }
      return {bypass:true,enabled:true};
    } finally { await native('SetMediaTrackInfo_Value',track,'I_FXEN',prior); }
  });
  await probe('CSurf_FlushUndo',['CSurf_FlushUndo'],'Flushes a pending control surface edit into the Undo stack and confirms the original pan is restored.',async sdk=>{
    const prior=await native('GetMediaTrackInfo_Value',track,'D_PAN');
    await native('Undo_OnStateChangeEx2',0,'Before SDK surface flush',1,0);
    await native('CSurf_OnPanChange',track,.47,false);
    try {
      await sdk('CSurf_FlushUndo',true);
      const label=await native('Undo_CanUndo2',0);
      check(label && label!=='Before SDK surface flush','flushed undo label');
      same(await native('Undo_DoUndo2',0),1,'Undo host notification');
      near(await native('GetMediaTrackInfo_Value',track,'D_PAN'),prior,'restored pan');
      return {label,restored:prior};
    } finally { await native('SetMediaTrackInfo_Value',track,'D_PAN',prior); }
  });
  for (const [name,args,sign] of [
    ['CSurf_OnFwd',[0],1],['CSurf_OnRew',[0],-1],['CSurf_OnRewFwd',[0,1],1]
  ]) {
    await probe(name,[name],'Observes the edit cursor move in the requested direction on a stopped transport.',async sdk=>{
      await stop();
      const before=await native('GetCursorPosition');
      await native('SetEditCurPos',2,false,false);
      try {
        await sdk(name,...args);
        const after=await until(()=>native('GetCursorPosition'),p=>(p-2)*sign>0,'cursor movement');
        return {start:2,after};
      } finally { await native('SetEditCurPos',before,false,false); }
    });
  }
  await probe('Loop_OnArrow',['Loop_OnArrow'],'Moves a two-second loop right and reads both resulting boundaries.',async sdk=>{
    const read=async()=> (await native('GetSet_LoopTimeRange2',0,false,true,0,0,false)).out;
    const before=await read();
    try {
      await native('GetSet_LoopTimeRange2',0,true,true,2,4,false);
      const snapped=await sdk('Loop_OnArrow',0,1);
      const after=await read();
      check(after.startOut>2,'moved loop '+JSON.stringify(after));
      near(after.endOut-after.startOut,2,'loop duration');
      return {snapped,after};
    } finally { await native('GetSet_LoopTimeRange2',0,true,true,before.startOut,before.endOut,false); }
  });
  await probe('AdvancePlaybackPosition',['AdvancePlaybackPosition'],'Steps an uninterrupted 480-sample block and checks the reported position and extent.',async sdk=>{
    await stop();
    const r=await sdk('AdvancePlaybackPosition',0,1,1.01,{int64:'0'},48000,480,0);
    same(r.returnValue,0,'uninterrupted block flags');
    near(r.out.npos,1.01,'next block position');
    same(r.out.max_spls,480,'block length');
    return r.out;
  });
  await probe('ArmCommand',['ArmCommand'],'Arms a valid built-in main action then clears its ID and section.',async sdk=>{
    try {
      for (const cmd of [40297,0]) {
        await sdk('ArmCommand',cmd,'');
        const found=await native('GetArmedCommand',null,128);
        same(found.returnValue,cmd,'armed ID');
        if (cmd) same(found.out.secOut,'','main section');
      }
      return {command:40297,cleared:true};
    } finally { await native('ArmCommand',0,''); }
  });
  const scriptId=async()=>Number(await reaper.fs.readText('sdk-toggle-id.txt'));
  const casesForToggle=['SetToggleCommandState','GetToggleCommandState2'];
  for (const name of casesForToggle) {
    await probe(name,[name],'Sets a real installed ReaScript action on and off and compares the main action section toggle state.',async sdk=>{
      const cmd=await scriptId(), section=await native('SectionFromUniqueID',0);
      const write=name==='SetToggleCommandState' ? sdk : native;
      const read=name==='SetToggleCommandState' ? () => native('GetToggleCommandStateEx',0,cmd) : () => sdk(name,section,cmd);
      for (const state of [1,0]) {
        check(await write('SetToggleCommandState',0,cmd,state),'set script toggle');
        same(await read(),state,'main action toggle');
      }
      return {action:cmd,states:[1,0]};
    });
  }
  await probe('KBD_OnMainActionEx',['KBD_OnMainActionEx'],'Dispatches the built-in unselect-all-tracks action and confirms the selection count.',async sdk=>{
    await native('SetOnlyTrackSelected',track);
    try {
      same(await native('CountSelectedTracks',0),1,'selected fixture track');
      await sdk('KBD_OnMainActionEx',40297,0,0,0,null,0);
      same(await native('CountSelectedTracks',0),0,'tracks unselected by host action');
      return {command:40297,before:1,after:0};
    } finally { await native('SetOnlyTrackSelected',track); }
  });
  await probe('MIDI_eventlist_Destroy',['MIDI_eventlist_Destroy'],'Creates an owned MIDI event list and confirms its handle becomes invalid after SDK destruction.',async sdk=>{
    const list=await native('MIDI_eventlist_Create');
    check(list,'event list');
    await native('method',list,'AddItem',{frameOffset:0,bytes:[144,60,100]});
    await sdk('MIDI_eventlist_Destroy',list);
    const error=await native('method',list,'GetSize').then(()=>null,error=>error);
    same(error?.code,'INVALID_HANDLE','destroyed resource handle');
    return {handleInvalidated:true};
  });
  await probe('TakeFX_SetParam',['TakeFX_SetParam'],'Writes the seeded JSFX slider through the raw parameter API and reads its normalized value.',async sdk=>{
    const old=await native('TakeFX_GetParamNormalized',take,0,0);
    try {
      check(await sdk('TakeFX_SetParam',take,0,0,.73),'set raw slider');
      near(await native('TakeFX_GetParamNormalized',take,0,0),.73,'take slider');
      return {before:old,after:.73};
    } finally { await native('TakeFX_SetParamNormalized',take,0,0,old); }
  });
  await probe('TrackFX_GetEQ',['TrackFX_GetEQ'],'Requests ReaEQ instantiation, verifies the effect identity, and reads the existing index without another insertion.',async sdk=>{
    const count=await native('TrackFX_GetCount',target);
    const fx=await sdk('TrackFX_GetEQ',target,true);
    check(fx>=0,'ReaEQ available');
    try {
      same(await native('TrackFX_GetCount',target),count+1,'instantiated effect count');
      check((await native('TrackFX_GetFXName',target,fx,null,256)).out.bufOut.includes('ReaEQ'),'ReaEQ identity');
      same(await sdk('TrackFX_GetEQ',target,false),fx,'existing EQ index');
      return {index:fx,created:true};
    } finally { await native('TrackFX_Delete',target,fx); }
  });
  await probe('TrackFX_SetEQBandEnabled',['TrackFX_SetEQBandEnabled'],'Disables and re-enables a seeded ReaEQ band and reads the host band flag.',async sdk=>{
    const fx=await native('TrackFX_GetEQ',target,true);
    check(fx>=0,'ReaEQ available');
    try {
      for (const enabled of [false,true]) {
        check(await sdk('TrackFX_SetEQBandEnabled',target,fx,1,0,enabled),'write low shelf flag');
        same(await native('TrackFX_GetEQBandEnabled',target,fx,1,0),enabled,'read low shelf flag');
      }
      return {band:'low shelf',states:[false,true]};
    } finally { await native('TrackFX_Delete',target,fx); }
  });
  await probe('TrackFX_SetEQParam',['TrackFX_SetEQParam'],'Adjusts the low shelf frequency by normalized and native values and verifies the actual ReaEQ parameter.',async sdk=>{
    const fx=await native('TrackFX_GetEQ',target,true);
    check(fx>=0,'ReaEQ available');
    try {
      check(await sdk('TrackFX_SetEQParam',target,fx,1,0,0,.33,true),'set normalized frequency');
      const found=await native('TrackFX_GetEQParam',target,fx,0,null,null,null,null);
      check(found.returnValue && found.out.bandtypeOut===1,'EQ parameter identity '+JSON.stringify(found));
      near(found.out.normvalOut,.33,'normalized frequency',.001);
      check(await sdk('TrackFX_SetEQParam',target,fx,1,0,0,500,false),'set native frequency');
      const formatted=await native('TrackFX_GetFormattedParamValue',target,fx,0,null,128);
      near(parseFloat(formatted.out.bufOut),500,'frequency in Hz',1);
      return {band:'low shelf',normalized:.33,hz:500};
    } finally { await native('TrackFX_Delete',target,fx); }
  });
  await probe('ThemeLayout_GetParameter',['ThemeLayout_GetParameter'],'Reads the installed theme parameter name, value, default and bounds, then checks an invalid index.',async sdk=>{
    const r=await sdk('ThemeLayout_GetParameter',0,null,null,null,null,null);
    if (!r.returnValue) blocked('The current theme exposes no layout parameters.');
    const {valueOutOptional,defValueOutOptional,minValueOutOptional,maxValueOutOptional}=r.out;
    check(valueOutOptional>=minValueOutOptional && valueOutOptional<=maxValueOutOptional &&
      defValueOutOptional>=minValueOutOptional && defValueOutOptional<=maxValueOutOptional,'theme range '+JSON.stringify(r));
    check(!(await sdk('ThemeLayout_GetParameter',99999,null,null,null,null,null)).returnValue,'missing theme parameter');
    return r;
  });
  await probe('ThemeLayout_SetParameter',['ThemeLayout_SetParameter'],'Writes a nonpersistent layout parameter and independently reads the changed and restored values.',async sdk=>{
    for(let index=0;index<256;++index) {
      const r=await native('ThemeLayout_GetParameter',index,null,null,null,null,null);
      if(!r.returnValue) break;
      const {valueOutOptional:old,minValueOutOptional:min,maxValueOutOptional:max}=r.out;
      if(min>=max) continue;
      const next=old===max?min:max;
      try {
        check(await sdk('ThemeLayout_SetParameter',index,next,false),'set theme parameter');
        const changed=await native('ThemeLayout_GetParameter',index,null,null,null,null,null);
        same(changed.out.valueOutOptional,next,'read theme parameter');
        return {index,previous:old,changed:next};
      } finally { await native('ThemeLayout_SetParameter',index,old,false); }
    }
    blocked('The current theme exposes no adjustable layout parameter.');
  });
  await probe('ThemeLayout_GetLayout',['ThemeLayout_GetLayout'],'Enumerates a layout section and checks its declared DPI scale and absent layout index.',async sdk=>{
    const section=await sdk('ThemeLayout_GetLayout','seclist',0,null,256);
    check(section.returnValue && section.out.nameOut,'available layout section');
    const dpi=await sdk('ThemeLayout_GetLayout',section.out.nameOut,-3,null,256);
    check(dpi.returnValue && Number(dpi.out.nameOut)>0,'layout scale '+JSON.stringify(dpi));
    const absent=await sdk('ThemeLayout_GetLayout',section.out.nameOut,99999,null,256);
    same(absent.returnValue,false,'missing layout index');
    return {section:section.out.nameOut,scale:Number(dpi.out.nameOut)};
  });
  await probe('SetThemeColor',['SetThemeColor'],'Changes a valid UI color without persistence, reads it back, and restores the original raw color.',async sdk=>{
    const key='col_main_bg2';
    const before=await native('GetThemeColor',key,0);
    check(before>=0,'valid theme color');
    try {
      const color=0x563412;
      check((await sdk('SetThemeColor',key,color,1))>=0,'set color');
      same(await native('GetThemeColor',key,0),color,'theme color readback');
      return {key,before,color};
    } finally { await native('SetThemeColor',key,before,1); }
  });
  await probe('ResolveWildcards',['ResolveWildcards'],'Expands the current region name at an explicit timeline position into a native output buffer.',async sdk=>{
    const r=await sdk('ResolveWildcards',0,6,'$region',null,256);
    same(r.out.resolvedStringNeedBig,'SDK fixture region','region wildcard');
    return {position:6,expanded:r.out.resolvedStringNeedBig};
  });
  await windowsCases(objects,helpers);
  await projectCases(objects,helpers);
  await actionCases(objects,helpers);
  await transportAndDisplayCases(objects,helpers);
  await lifecycleCases(objects,helpers);
  await hostEffects(objects,helpers);
  await modalCases(objects,helpers);
  await observedCases(objects,helpers);
}

async function hostEffects({track,item,take}, {probe,native,check,near,same,until,blocked,settings}) {
  for(const name of ['RefreshToolbar','RefreshToolbar2']) {
    await probe(name,[name],'Observes REAPER querying the toggle callback of an action placed on the isolated main toolbar.',async sdk=>{
      if(!settings.surface) blocked('Requires the SDK action hook fixture.');
      const command=await native('NamedCommandLookup','_REAWEBSDKFIXTUREACTION');
      check(command>0,'custom toolbar action');
      const read=()=>reaper.fs.readText('surface.txt').catch(()=>'');
      const before=await read();
      await sdk(name,...(name==='RefreshToolbar2'?[0,command]:[command]));
      const after=await until(read,s=>s.slice(before.length).includes('togglequery '),'REAPER requested toolbar state');
      return {command,query:after.slice(before.length).split('\n').find(s=>s.startsWith('togglequery '))};
    });
  }
  await probe('GetLastTouchedFX',['GetLastTouchedFX'],'Reads the track and FX parameter reached through an actual host parameter write and edit completion.',async sdk=>{
    const before=await native('TrackFX_GetParamNormalized',track,0,0);
    try {
      await native('TrackFX_Show',track,0,3);
      check(await native('TrackFX_SetParamNormalized',track,0,0,.59),'edit seeded JSFX slider');
      await native('TrackFX_EndParamEdit',track,0,0);
      const r=await sdk('GetLastTouchedFX',null,null,null);
      check(r.returnValue,'host last touched FX parameter');
      same([r.out.tracknumberOut,r.out.fxnumberOut,r.out.paramnumberOut],[1,0,0],'last touched parameter identity');
      return {track:1,fx:0,parameter:0};
    } finally {
      await native('TrackFX_SetParamNormalized',track,0,0,before);
      await native('TrackFX_Show',track,0,2);
    }
  });
  await probe('last-touched-fx-modern',['GetTouchedOrFocusedFX'],
    'Reads the exact track, FX and parameter after an edit through the host FX gesture.',
    async sdk=>{
      const before=await native('TrackFX_GetParamNormalized',track,0,0);
      try {
        check(await native('TrackFX_SetParamNormalized',track,0,0,before===.81?.19:.81),'edit fixture gain');
        await native('TrackFX_EndParamEdit',track,0,0);
        const r=await sdk('GetTouchedOrFocusedFX',0,null,null,null,null,null);
        check(r.returnValue,'last touched FX is available');
        same([r.out.trackidxOut,r.out.itemidxOut,r.out.fxidxOut,r.out.parmOut],[0,-1,0,0],'last touched FX details');
        return {track:0,fx:0,parameter:0};
      } finally { await native('TrackFX_SetParamNormalized',track,0,0,before); }
    });
  for(const [prefix,owner] of [['TrackFX',track],['TakeFX',take]]) {
    const name=prefix+'_EndParamEdit';
    await probe(name,[name],'Closes a native parameter gesture and observes the REAPER last-touched parameter.',async sdk=>{
      const old=await native(prefix+'_GetParamNormalized',owner,0,0);
      const next=old===.64?.37:.64;
      try {
        await native(prefix+'_Show',owner,0,3);
        check(await native(prefix+'_SetParamNormalized',owner,0,0,next),'write requested parameter');
        check(await sdk(name,owner,0,0),'end parameter gesture');
        const r=await native('GetTouchedOrFocusedFX',0,null,null,null,null,null);
        check(r.returnValue,'last touched parameter available');
        same([r.out.trackidxOut,r.out.fxidxOut,r.out.parmOut],[0,0,0],'last touched parameter identity');
        same(r.out.itemidxOut,prefix==='TakeFX'?0:-1,'FX owner');
        near(await native(prefix+'_GetParamNormalized',owner,0,0),next,'new FX value');
        return {owner:prefix,parameter:0,value:next};
      } finally {
        await native(prefix+'_SetParamNormalized',owner,0,0,old);
        await native(prefix+'_Show',owner,0,2);
      }
    });
  }
  for(const name of ['CreateMIDIInput','CreateMIDIOutput']) {
    await probe(name,[name],'Opens an enabled MIDI device and confirms release invalidates the resource handle.',async sdk=>{
      const side=name==='CreateMIDIInput'?'Input':'Output';
      const total=await native('GetNumMIDI'+side+'s');
      let foundEnabled=false;
      for(let index=0;index<total;++index) {
        const port=await native('GetMIDI'+side+'Name',index,null,256);
        if(!port.returnValue || !port.out.nameout) continue;
        const expected=settings.jackMidi?'ReaWeb SDK Loopback:fixture_'+(side==='Input'?'out':'in'):'ReaWeb SDK Loopback';
        if(settings.midiLoopback && port.out.nameout!==expected) continue;
        foundEnabled=true;
        const device=side==='Input'?await sdk(name,index):await sdk(name,index,false,null);
        if(!device) continue;
        await reaper.native.release(device);
        const error=await native('method',device,'GetReadBuf').then(()=>null,error=>error);
        same(error?.code,'INVALID_HANDLE','released hardware handle');
        return {deviceIndex:index,released:true};
      }
      blocked(foundEnabled?'Enabled MIDI slots did not return an openable device.':'No enabled MIDI '+side.toLowerCase()+' is enumerated in the isolated host.');
    });
  }
  for(const [label,message] of [['SendMIDIMessageToHardware',[0x9e,71,91]],['midi-hardware-sysex',[0xf0,0x7d,0x44,0x21,0x00,0x01,0xf7]]]) {
  await probe(label,['SendMIDIMessageToHardware'],'Sends the exact packet into a configured private virtual loopback and matches the received bytes.',async sdk=>{
    const sysex=message[0]===0xf0;
    const loopback=async()=> (await reaper.fs.readText('sdk-midi-loopback.txt').catch(()=>'')).trim()
      .split(/\r?\n/).filter(line=>line===message.join(' ')).length;
    if(settings.jackMidi) {
      const index=settings.midiOutput;
      const port=await native('GetMIDIOutputName',index,null,256);
      same(port.out.nameout,'ReaWeb SDK Loopback:fixture_in','isolated JACK destination');
      const before=await loopback();
      try {
        await sdk('SendMIDIMessageToHardware',index,message,message.length);
        const received=await until(loopback,count=>count>before,'independent JACK MIDI destination received bytes');
        return {output:index,message,received:received-before};
      } finally { if(!sysex) await native('SendMIDIMessageToHardware',index,[0x8e,71,0],3); }
    }
    const ports=async side=>{
      const result=new Map();
      const count=await native('GetNumMIDI'+side+'s');
      for(let index=0;index<count;++index) {
        const port=await native('GetMIDI'+side+'Name',index,null,256);
        const name=port.out.nameout;
        if(port.returnValue && name==='ReaWeb SDK Loopback') {
          result.set(name,index);
        }
      }
      return result;
    };
    const outputs=await ports('Output'), inputs=await ports('Input');
    const name=Array.from(outputs.keys()).find(label=>inputs.has(label));
    if(!name) blocked('No enabled input and output share a designated virtual MIDI loopback name.');
    const device=await native('CreateMIDIInput',inputs.get(name));
    check(device,'create loopback input');
    try {
      await native('method',device,'start');
      const before=settings.midiLoopback?await loopback():null;
      await sdk('SendMIDIMessageToHardware',outputs.get(name),message,message.length);
      if(before!==null) await until(loopback,n=>n>before,'independent CoreMIDI destination received bytes');
      await until(async()=>{
        await native('method',device,'SwapBufs',Math.trunc(performance.now()));
        return await native('method',device,'GetReadBuf');
      },events=>Array.isArray(events) && events.some(event=>JSON.stringify(event.bytes)===JSON.stringify(message)),'virtual MIDI loopback bytes');
      return {input:inputs.get(name),output:outputs.get(name),message,observedDestination:before!==null};
    } finally {
      if(!sysex) await native('SendMIDIMessageToHardware',outputs.get(name),[0x8e,71,0],3);
      await native('method',device,'stop');
      await reaper.native.release(device);
    }
  });
  }
}

export async function projectSwitchCase({probe,native,check,same,until}) {
  await probe('SelectProjectInstance',['SelectProjectInstance'],'Confirms normal project switch completion, active tab readback and retirement of the old project handles.',async(sdk,mode)=>{
    const tabs=await reaper.fs.readText('sdk-project-tabs.txt');
    const other=tabs.trim().split(/\r?\n/).map(line=>/^(\d+) other (.+)$/.exec(line)).find(Boolean);
    const initial=tabs.trim().split(/\r?\n/).map(line=>/^(\d+) active (.+)$/.exec(line)).find(Boolean);
    check(other,'REAPER has a second populated project tab '+JSON.stringify(tabs));
    const index=Number(other[1]);
    const stale=await native('GetTrack',0,0);
    check(stale && initial,'original project track');
    if(mode==='run') {
      const stillActive=await reaper.native.run('SelectProjectInstance(0); return GetTrack(0,0)');
      same(stillActive?.handle,stale.handle,'selecting the current project preserves the request');
    }
    const project=(await native('EnumProjects',index,null,0)).returnValue;
    check(project?.handle,'SDK project handle from EnumProjects');
    same(await sdk('SelectProjectInstance',project),null,'normal void completion from SDK handle');
    const mark=await until(()=>reaper.fs.readText('sdk-project-switch.txt').catch(()=>''),Boolean,'alternate project selected in REAPER');
    same(mark,other[2],'active project track');
    const trackName=async track=> (await native('GetTrackName',track,null,256)).out.bufOut;
    same(await trackName(await native('GetTrack',0,0)),mark,'following request sees the new project');
    const staleError=await trackName(stale).then(()=>null,error=>error);
    same(staleError?.code,'INVALID_HANDLE','old track handle retired');
    if(mode==='run') {
      const selected=await reaper.native.run(`
        const old=GetTrack(0,0)
        SelectProjectInstance(input)
        const fresh=GetTrack(0,0)
        return {fresh, name:GetTrackName(fresh,null,256).out.bufOut, stale:ValidatePtr2(0,old,'MediaTrack*')}
      `,{projectIndex:Number(initial[1])});
      same([selected.name,selected.stale],[initial[2],false],'same request sees the selected tab and retires prior handles');
      same(await trackName(selected.fresh),initial[2],'new handle survives the switch response');
    }
    return {projectIndex:index,firstTrack:mark,oldHandleInvalid:true,runBoundaryChecked:mode==='run'};
  });
}

async function lifecycleCases({track,target,item,stop}, {probe,native,check,near,same,until,delay,blocked,settings}) {
  await probe('projectconfig_var_addr',['projectconfig_var_addr'],'Reads the documented metronome offset and resolves the current projects metronome source.',async sdk=>{
    const offset=(await native('projectconfig_var_getoffs','__metronome_ptr',null)).returnValue;
    check(offset>=0,'native metronome offset');
    const toggle=40364;
    const before=await native('GetToggleCommandState',toggle);
    await stop();
    if(!before) await native('Main_OnCommand',toggle,0);
    try {
      await native('OnPlayButton');
      await until(()=>native('GetPlayState'),s=>(s&1)!==0,'metronome transport active');
      const source=await sdk('projectconfig_var_addr',0,offset);
      if(!source) blocked('The active clock did not expose a custom metronome PCM source in this project.');
      const length=await native('GetMediaSourceLength',source,null);
      check(length.returnValue>0,'metronome source duration');
      return {offset,length:length.returnValue};
    } finally {
      await stop();
      if(!before) await native('Main_OnCommand',toggle,0);
    }
  });
  for(const name of ['Main_UpdateLoopInfo','UpdateTimeline','UpdateItemLanes']) {
    await probe(name,[name],'Applies a native timeline update and inspects the affected REAPER project state.',async sdk=>{
      if(name==='Main_UpdateLoopInfo') {
        const oldRepeat=await native('GetSetRepeat',-1), cursor=await native('GetCursorPosition');
        const prior=(await native('GetSet_LoopTimeRange2',0,false,true,0,0,false)).out;
        try {
          await native('GetSetRepeat',1);
          await native('GetSet_LoopTimeRange2',0,true,true,.2,.45,false);
          await native('SetEditCurPos',.2,false,false);
          await sdk(name,0);
          await native('OnPlayButton');
          const count=()=>native('GetPlayLoopCnt',0,null);
          const result=await until(count,r=>Number(r.returnValue?.int64||0)>0,'short range loops during playback');
          return {loop:[.2,.45],cycles:result.returnValue.int64};
        } finally {
          await stop();
          await native('GetSetRepeat',oldRepeat);
          await native('SetEditCurPos',cursor,false,false);
          await native('GetSet_LoopTimeRange2',0,true,true,prior.startOut,prior.endOut,false);
        }
      }
      const oldMode=await native('GetMediaTrackInfo_Value',track,'I_FREEMODE');
      if(name==='UpdateTimeline') {
        let fixtureHit;
        if(settings.platform==='darwin' && settings.surface) {
          await waitForMacEvaluation(delay);
          const position=await native('GetMediaItemInfo_Value',item,'D_POSITION');
          await observerValue('focus-main timeline',until);
          await native('SetOnlyTrackSelected',track);
          await native('SetMediaTrackInfo_Value',track,'B_SHOWINTCP',1);
          await native('GetSet_ArrangeView2',0,true,0,0,Math.max(0,position-.25),position+5);
          await native('TrackList_AdjustWindows',false);
          await native('UpdateArrange');
          await delay(180);
          fixtureHit=await macFixtureClick('arrange',until);
        }
        const read=async()=>({
          y:await native('GetMediaItemInfo_Value',item,'I_LASTY'),
          height:await native('GetMediaItemInfo_Value',item,'I_LASTH'),
        });
        const before=await read();
        const originalPosition=await native('GetMediaItemInfo_Value',item,'F_FREEMODE_Y');
        const originalHeight=await native('GetMediaItemInfo_Value',item,'F_FREEMODE_H');
        try {
          await native('SetMediaTrackInfo_Value',track,'I_FREEMODE',1);
          await native('SetMediaItemInfo_Value',item,'F_FREEMODE_Y',.42);
          await native('SetMediaItemInfo_Value',item,'F_FREEMODE_H',.42);
          await sdk(name);
          if(settings.platform==='darwin' && settings.surface) {
            await delay(180);
            const bridge=await read();
            if(before.height>0) {
              await native('SetMediaTrackInfo_Value',track,'I_FREEMODE',oldMode);
              await native('UpdateArrange');
              await native('SetMediaTrackInfo_Value',track,'I_FREEMODE',1);
              await native('SetMediaItemInfo_Value',item,'F_FREEMODE_Y',.42);
              await native('SetMediaItemInfo_Value',item,'F_FREEMODE_H',.42);
            }
            await cppReference('timeline',until,delay);
            await delay(180);
            const reference=await read();
            if(bridge.height<=0 && reference.height<=0)
              blocked('Bridge and C++ leave the fixture item outside measurable arrange geometry. '+JSON.stringify({fixtureHit,before,bridge,reference}));
            same(bridge,reference,'same arrange geometry after direct C++ SDK refresh');
          }
          const after=await until(read,g=>g.y>before.y && g.height<before.height,'free item position redrawn');
          return {before,after};
        } finally {
          await native('SetMediaItemInfo_Value',item,'F_FREEMODE_Y',originalPosition);
          await native('SetMediaItemInfo_Value',item,'F_FREEMODE_H',originalHeight);
          await native('SetMediaTrackInfo_Value',track,'I_FREEMODE',oldMode);
          await native('UpdateTimeline');
        }
      }
      const initial=await native('GetMediaTrackInfo_Value',track,'I_NUMFIXEDLANES');
      try {
        await native('SetMediaTrackInfo_Value',track,'I_FREEMODE',2);
        await native('UpdateTimeline');
        const result=await sdk(name,0);
        const lanes=await native('GetMediaTrackInfo_Value',track,'I_NUMFIXEDLANES');
        check(lanes>0 && typeof result==='boolean','fixed lanes layout '+JSON.stringify({lanes,result}));
        return {initial,lanes,changed:result};
      } finally {
        await native('SetMediaTrackInfo_Value',track,'I_FREEMODE',oldMode);
        await native('UpdateTimeline');
      }
    });
  }
  await probe('PluginWantsAlwaysRunFx',['PluginWantsAlwaysRunFx'],'Counts actual JSFX audio blocks while transport is stopped and verifies a balanced pair starts and stops processing.',async sdk=>{
    await stop();
    const read=async()=>{
      const text=await reaper.fs.readText('sdk-fx-heartbeat.txt').catch(()=>'');
      const [blocks,at]=text.trim().split(/\s+/).map(Number);
      return {blocks,at};
    };
    await until(read,v=>v.at>0,'independent stopped FX observer');
    await delay(1900);
    const idle=await read();
    const stopped=await until(read,v=>v.at>idle.at+.28,'stopped FX baseline');
    same(stopped.blocks,idle.blocks,'idle processing disabled');
    await sdk('PluginWantsAlwaysRunFx',1);
    let released=false;
    try {
      const running=await until(read,v=>v.blocks>stopped.blocks+3,'host processes stopped FX');
      check((await native('GetPlayState'))===0,'transport remained stopped');
      await sdk('PluginWantsAlwaysRunFx',-1);
      released=true;
      const settled=await until(read,v=>v.at>running.at+.25,'end of requested FX processing');
      const final=await until(read,v=>v.at>settled.at+.26,'FX processing remains stopped');
      same(final.blocks,settled.blocks,'stopped after releasing the request');
      return {idleBlocks:stopped.blocks,runningBlocks:running.blocks,finalBlocks:final.blocks};
    } finally { if(!released) await native('PluginWantsAlwaysRunFx',-1); }
  });
  const reduceOpenFiles = (caseName,flags) => probe(caseName,['reduce_open_files'],
    'Forces actual PCM reads through REAPER, trims the idle file pool and verifies media can be read again.',async(sdk,mode)=>{
    const bytes=await reaper.fs.readBinary('streamed.wav');
    const items=[];
    const sample=async clip=>{
      const accessor=await native('CreateTakeAudioAccessor',clip);
      check(accessor,'audio accessor');
      try {
        const result=await until(()=>native('GetAudioAccessorSamples',accessor,48000,1,.125,16,null),
          result=>result.returnValue>0,'real WAV read');
        const samples=Object.values(result.out).find(Array.isArray);
        check(samples?.length===16,'16 returned samples');
        near(samples[0],.25,'known WAV amplitude');
      } finally { await native('DestroyAudioAccessor',accessor); }
    };
    try {
      for(let index=0;index<5;++index) {
        const file='file-cache-'+mode+'-'+index+'.wav';
        await reaper.fs.writeBinary(file,bytes);
        const source=await native('PCM_Source_CreateFromFile',settings.directory+'/'+file);
        check(source,'cached media source');
        const mediaItem=await native('AddMediaItemToTrack',target);
        items.push(mediaItem);
        const clip=await native('AddTakeToMediaItem',mediaItem);
        check(await native('SetMediaItemTake_Source',clip,source),'media attached');
        await native('SetMediaItemPosition',mediaItem,index,false);
        await native('SetMediaItemLength',mediaItem,.5,false);
        await native('UpdateItemInProject',mediaItem);
        await sample(clip);
      }
      await delay(350);
      const closed=flags===3
        ? await until(()=>sdk('reduce_open_files',flags),count=>count>0,'incremental release of cached files')
        : await sdk('reduce_open_files',flags);
      check(closed>0,'host reports closing cached files '+closed);
      await sample(await native('GetActiveTake',items[0]));
      return {closed,flags,reopened:true};
    } finally {
      for(const mediaItem of items) await native('DeleteTrackMediaItem',target,mediaItem);
    }
  });
  await reduceOpenFiles('reduce_open_files',2);
  if (settings.cases.includes('reduce_open_files-incremental')) await reduceOpenFiles('reduce_open_files-incremental',3);
  if(settings.cases.includes('ClearPeakCache-generation')) await probe('ClearPeakCache-generation',['ClearPeakCache'],
    'Reads the host peak-cache invalidation generation across idle controls, bridge calls, and a native C++ call.',
    async sdk=>{
      const read=async()=>Number(await observerValue('state peak',until));
      const before=await read();
      check(Number.isInteger(before),'build-specific peak generation available');
      same(await read(),before,'idle generation unchanged');
      await sdk('ClearPeakCache');
      const after=await read();
      same(after,(before+1)>>>0,'native cache generation advanced once');
      same(await read(),after,'stable generation before second call');
      await sdk('ClearPeakCache');
      const repeated=await read();
      same(repeated,(after+1)>>>0,'second invalidation');
      await cppReference('clear',until,delay);
      const reference=await read();
      same(reference,(repeated+1)>>>0,'native C++ invalidation');
      return {before,after,repeated,reference};
    });
  if(settings.cases.includes('ClearPeakCache-peak-reader')) await probe('ClearPeakCache-peak-reader',['ClearPeakCache'],
    'Replaces a generated .reapeaks file while an existing peak reader remains open.',async(sdk,mode)=>{
      const file='peak-oracle-'+mode+'.wav';
      const path=settings.directory+'/'+file;
      const cache='peaks/'+file+'.reapeaks';
      await reaper.fs.writeBinary(file,await reaper.fs.readBinary('source.wav'));
      const build=async amplitude=>{
        const builder=await native('PeakBuild_Create',null,path,48000,1);
        check(builder,'peak file builder');
        try {
          const samples=new Array(512).fill(amplitude);
          for(let i=0;i<48;++i)
            await native('method',builder,'ProcessSamples',[samples],512,1,0,1);
        } finally { await reaper.native.release(builder); }
        check((await reaper.fs.stat(cache)).exists,'native .reapeaks output');
      };
      await build(.125);
      await reaper.fs.moveFile(cache,'peak-oracle-'+mode+'.replacement');
      await build(.25);
      const open=()=>native('PeakGet_Create',path,48000,1);
      const read=async reader=>{
        const peaks=await native('method',reader,'GetPeakInfo',{channels:1,rate:10,points:4});
        return peaks.points ? Math.max(...peaks.max) : null;
      };
      const fresh=async()=>{
        const reader=await open();
        if(!reader) return null;
        try { return await read(reader); }
        finally { await reaper.native.release(reader); }
      };
      const old=value=>value!==null&&Math.abs(value-.25)<.01;
      const updated=value=>value!==null&&Math.abs(value-.125)<.01;
      let pinned=await open();
      check(pinned && old(await read(pinned)),'original peak reader sees 0.25');
      try {
        await reaper.fs.writeText('sdk-peak-swap.txt',mode,{overwrite:true});
        const lines=await until(async()=> (await reaper.fs.readText('sdk-peak-swap-result.txt').catch(()=>'')).trim().split(/\r?\n/),
          data=>data[0]===mode&&data.length===2,'replacement .reapeaks file on disk');
        if(lines[1]!=='replaced') blocked('Cannot replace the isolated peak file while its reader is alive: '+lines[1]);
        const before=await fresh();
        if(!old(before)) blocked('A fresh peak reader did not retain the old amplitude after file replacement: '+before);
        await sdk('ClearPeakCache');
        const after=await fresh();
        if(updated(after)) return {before,after,pinned:await read(pinned)};
        await cppReference('clear',until,delay);
        const reference=await fresh();
        if(reference!==after) throw Error('Native C++ and bridge peak readers differ '+JSON.stringify({before,after,reference}));
        await reaper.native.release(pinned);
        pinned=null;
        const released=await fresh();
        blocked('PeakGet_Create before='+before+', bridge='+after+', native C++='+reference+
          ', after releasing the last reader='+released+'.');
      } finally { if(pinned) await reaper.native.release(pinned); }
    });
  for(const caseName of ['ClearPeakCache','ClearPeakCache-atomic','MarkTrackItemsDirty']) {
    if(caseName==='ClearPeakCache-atomic' && !settings.cases.includes(caseName)) continue;
    const name=caseName==='ClearPeakCache-atomic'?'ClearPeakCache':caseName;
    await probe(caseName,[name],'Compares the actual take waveform before and after invalidating a cached version of a replaced synthetic WAV.',async(sdk,mode)=>{
      const file='wave-'+caseName+'-'+mode+'.wav';
      const cache='peaks/'+file+'.reapeaks';
      const path=settings.directory+'/'+file;
      await reaper.fs.writeBinary(file,await reaper.fs.readBinary('source.wav'));
      const audio=await native('AddMediaItemToTrack',target);
      let source,removed=false;
      try {
        const clip=await native('AddTakeToMediaItem',audio);
        source=await native('PCM_Source_CreateFromFile',path);
        check(source,'synthetic PCM source');
        if(await native('PCM_Source_BuildPeaks',source,0)) {
          try { await until(()=>native('PCM_Source_BuildPeaks',source,1),r=>r===0,'synthetic peak cache'); }
          finally { await native('PCM_Source_BuildPeaks',source,2); }
        }
        check(await native('SetMediaItemTake_Source',clip,source),'attach synthetic PCM source');
        source=null;
        await native('SetMediaItemLength',audio,.5,true);
        const read=async()=>{
          const r=await native('GetMediaItemTake_Peaks',clip,150,0,1,8,0,null);
          return r.out.buf?.length ? Math.max(...r.out.buf) : 0;
        };
        const original=await until(read,n=>Math.abs(n-.25)<.012,'original native peaks');
        await native('reduce_open_files',2);
        await reaper.fs.writeText('sdk-wave-replace.txt',file,{overwrite:true});
        const changed=await until(async()=> (await reaper.fs.readText('sdk-wave-replaced.txt').catch(()=>'')).trim().split(/\r?\n/),
          lines=>lines[0]===file && lines.length>1,'independent WAV replacement');
        if(changed[1]!=='changed') blocked('The independent file writer could not change the active synthetic source. '+changed[1]);
        if((await reaper.fs.stat(cache)).exists) await reaper.fs.moveFile(cache,cache+'.saved');
        await native('UpdateArrange');
        const cached=await read();
        if(Math.abs(cached-original)>.012) blocked('After replacement and a control redraw, the previous peak is no longer retained. There is no stale peak to isolate.');
        if(name==='ClearPeakCache') {
          const fresh=async()=>{
            const decoder=await native('PCM_Source_CreateFromFile',path);
            check(decoder,'fresh reader for the same file');
            try {
              const readback=await native('PCM_Source_GetPeaks',decoder,150,0,1,8,0,null);
              return readback.out.buf?.length?Math.max(...readback.out.buf):0;
            } finally { await native('PCM_Source_Destroy',decoder); }
          };
          const shared=await fresh();
          if(Math.abs(shared-original)>.012) blocked('A fresh source did not see the old peak. The stale peak is confined to the existing take, without a shared-cache control.');
          if(settings.platform!=='win32') {
            check(await native('DeleteTrackMediaItem',target,audio),'release the original take');
            removed=true;
            if(Math.abs(await fresh()-original)>.012)
              blocked('The stale peak disappeared when the last take released its decoder, so global invalidation cannot be isolated.');
          }
          await sdk(name);
          if(settings.platform==='win32' && settings.surface) {
            const settled=async()=>{
              let amplitude;
              for(let i=0;i<8;++i) {
                amplitude=await fresh();
                if(Math.abs(amplitude-.125)<.012) break;
                await delay(90);
              }
              return amplitude;
            };
            const updated=await settled();
            if(Math.abs(updated-.125)<.012) return {original,cached,shared,updated};
            await cppReference('clear',until,delay);
            const reference=await settled();
            if(Math.abs(reference-updated)<.012)
              blocked('A fresh decoder read '+updated+' after the bridge and '+reference+
                ' after the native C++ call. Releasing the last live take can evict the stale peak independently.');
            throw Error('Peak readback differs: bridge '+updated+', native C++ '+reference);
          }
          const updated=await until(fresh,n=>Math.abs(n-.125)<.012,'shared peak cache invalidated for fresh readers');
          return {original,cached,shared,updated};
        }
        await sdk(name,mode==='call'?target:null,mode==='call'?null:audio);
        await native('UpdateArrange');
        const updated=await until(read,n=>Math.abs(n-.125)<.012,'host peak cache refreshed');
        return {original,cached,updated};
      } finally {
        if(source) await native('PCM_Source_Destroy',source);
        if(!removed) await native('DeleteTrackMediaItem',target,audio);
      }
    });
  }
}

async function transportAndDisplayCases({target,item,take,stop}, {probe,native,check,same,id,until,delay,blocked,settings}) {
  await probe('kbd_translateAccelerator',['kbd_translateAccelerator'],'Passes a native Space key message and verifies the actual main transport starts and stops.',async sdk=>{
    await stop();
    const hwnd=await native('GetMainHwnd');
    const section=await native('SectionFromUniqueID',0);
    try {
      await sdk('kbd_translateAccelerator',hwnd,{key:32,down:true},section);
      await until(()=>native('GetPlayState'),state=>(state&1)!==0,'Space starts transport');
      await sdk('kbd_translateAccelerator',hwnd,{key:32,down:false},section);
      return {key:'Space',playing:true};
    } finally { await stop(); }
  });
  await probe('keyboard-message-fields',['kbd_translateAccelerator'],
    'Dispatches a typed key message with scan, repeat and point fields and observes the transport start.',async sdk=>{
      await stop();
      const hwnd=await native('GetMainHwnd');
      const section=await native('SectionFromUniqueID',0);
      const fields={key:32,system:false,scanCode:57,repeat:1,time:8,point:[2,4]};
      try {
        const handled=await sdk('kbd_translateAccelerator',hwnd,{...fields,down:true,previous:false},section);
        await until(()=>native('GetPlayState'),state=>(state&1)!==0,'typed Space starts transport');
        await sdk('kbd_translateAccelerator',hwnd,{...fields,down:false,previous:true},section);
        return {playing:true,handled};
      } finally { await stop(); }
    });
  for(const name of ['CSurf_OnRecord','StuffMIDIMessage','MIDI_GetRecentInputEvent','StuffMIDIMessage-native']) {
    const cppOnly=name==='StuffMIDIMessage-native';
    const sending=name==='StuffMIDIMessage' || cppOnly;
    const compareTransport=['linux','darwin'].includes(settings.platform);
    if(cppOnly && (!compareTransport || !settings.cases.includes(name))) continue;
    if(settings.platform && settings.platform!=='win32' && !sending) {
      const signal=name==='CSurf_OnRecord' ? 'The host transport enters recording and advances from the seeded cursor.'
        : 'Reads the fixed status, note and velocity sent to the native virtual MIDI input.';
      await probe(name,[name],signal,async sdk=>{
        if(name==='MIDI_GetRecentInputEvent') {
          try {
            await native('StuffMIDIMessage',0,0x90,61,97);
            const event=await until(()=>sdk(name,0,null,256,null,null,null,null),
              r=>r.returnValue>0 && r.out.bufOut[0]===0x90 && r.out.bufOut[1]===61 && r.out.bufOut[2]===97,
              'native virtual MIDI event');
            return {bytes:event.out.bufOut.slice(0,3),device:event.out.devIdxOut};
          } finally { await native('StuffMIDIMessage',0,0x80,61,0); }
        }
        await stop();
        const cursor=await native('GetCursorPosition');
        try {
          await native('SetEditCurPos',8,false,false);
          await sdk(name);
          const state=await until(()=>native('GetPlayState'),state=>(state&4)!==0,'recording transport');
          const position=await until(()=>native('GetPlayPosition'),position=>position>8.04,'advancing transport');
          return {state,position};
        } finally {
          await stop();
          await native('SetEditCurPos',cursor,false,false);
        }
      });
      continue;
    }
    await probe(name,[cppOnly?'StuffMIDIMessage':name],'Records a known note through the virtual MIDI keyboard in the isolated REAPER project.',async(sdk,_mode,record)=>{
      await stop();
      const keys=['I_RECINPUT','I_RECARM','I_RECMODE'];
      const saved=[];
      for(const key of keys) saved.push(await native('GetMediaTrackInfo_Value',target,key));
      const cursor=await native('GetCursorPosition');
      const start=name==='CSurf_OnRecord'?sdk:native;
      const sendCpp=async(_name,_device,status)=>
        same(await observerValue('probe-review-stuff-midi '+status,until),'sent','C++ SDK sent virtual keyboard event');
      const send=cppOnly?sendCpp:name==='StuffMIDIMessage'?sdk:native;
      const before=await native('CountTrackMediaItems',target);
      try {
        await native('SetEditCurPos',8,false,false);
        await native('SetMediaTrackInfo_Value',target,'I_RECINPUT',4096+62*32);
        await native('SetMediaTrackInfo_Value',target,'I_RECMODE',0);
        await native('SetMediaTrackInfo_Value',target,'I_RECARM',1);
        await start('CSurf_OnRecord');
        await until(()=>native('GetPlayState'),s=>(s&4)!==0,'recording transport');
        const compare=sending && compareTransport && settings.surface;
        if(compare) await until(()=>native('GetPlayPosition'),position=>position>8.05,'advancing recording cursor');
        await send('StuffMIDIMessage',0,0x90,61,97);
        if(name==='MIDI_GetRecentInputEvent') {
          const recent=await until(()=>sdk(name,0,null,256,null,null,null,null),
            r=>r.returnValue>0 && r.out.bufOut[0]===0x90 && r.out.bufOut[1]===61 && r.out.bufOut[2]===97,'virtual MIDI recent event');
          check(Number.isInteger(recent.out.devIdxOut),'recent MIDI source');
        }
        await delay(150);
        await send('StuffMIDIMessage',0,0x80,61,0);
        await delay(70);
        await stop();
        let count=await native('CountTrackMediaItems',target);
        if(compare && !cppOnly && count===before) {
          await native('SetEditCurPos',8,false,false);
          await start('CSurf_OnRecord');
          await until(()=>native('GetPlayPosition'),position=>position>8.05,'advancing C++ control recording');
          await sendCpp('StuffMIDIMessage',0,144);
          await delay(150);
          await sendCpp('StuffMIDIMessage',0,128);
          await delay(70);
          await stop();
          count=await native('CountTrackMediaItems',target);
          if(count===before) blocked('The virtual MIDI input created no recording through the bridge or the C++ SDK.');
          throw Error('C++ SDK produced a recording in the control, while the bridge did not.');
        }
        check(count>before,'created recorded MIDI item');
        const recorded=await native('GetActiveTake',await native('GetTrackMediaItem',target,count-1));
        const note=await native('MIDI_GetNote',recorded,0,null,null,null,null,null,null,null);
        check(note.returnValue,'recorded MIDI note');
        same([note.out.pitchOut,note.out.velOut],[61,97],'recorded note and velocity');
        if(cppOnly) {
          record('StuffMIDIMessage',[0,144,61,97],null);
          record('StuffMIDIMessage',[0,128,61,0],null);
        }
        return {pitch:61,velocity:97,source:'REAPER virtual MIDI keyboard'};
      } finally {
        await stop();
        for(let i=(await native('CountTrackMediaItems',target))-1;i>=before;--i)
          await native('DeleteTrackMediaItem',target,await native('GetTrackMediaItem',target,i));
        for(let index=0;index<keys.length;++index) await native('SetMediaTrackInfo_Value',target,keys[index],saved[index]);
        await native('SetEditCurPos',cursor,false,false);
      }
    });
  }
  await probe('CSurf_ScrubAmt',['CSurf_ScrubAmt'],'Checks movement of transport or edit cursor as the surface scrubs a known project range.',async sdk=>{
    await stop();
    const old=await native('GetCursorPosition');
    await native('SetEditCurPos',1,false,false);
    try {
      await sdk('CSurf_ScrubAmt',4);
      const after=await until(async()=>({edit:await native('GetCursorPosition'),play:await native('GetPlayPosition'),state:await native('GetPlayState')}),
        p=>p.edit>1.0001 || ((p.state&1)!==0 && p.play>1.0001),'surface scrub movement');
      return after;
    } finally {
      await native('CSurf_ScrubAmt',0);
      await stop();
      await native('SetEditCurPos',old,false,false);
    }
  });
  const snapshot=async()=>reaper.fs.readText('sdk-ui.json').then(JSON.parse,()=>({windows:[]}));
  let verifiedPoint;
  const testPoint=async()=>{
    if(verifiedPoint) return verifiedPoint;
    const main=await until(async()=> (await snapshot()).windows.find(w=>w.class==='REAPERwnd'),Boolean,'REAPER main window bounds');
    const [left,top,right,bottom]=main.rect;
    await reaper.window.setSize(250,160);
    await reaper.window.setPosition(right-310,bottom-220);
    const oracle=(await reaper.fs.readText('sdk-arrange-point.txt').catch(()=>'' )).trim();
    if(oracle) {
      const point=oracle.split(/\s+/).map(Number);
      const found=await native('GetItemFromPoint',...point,true,null);
      if(id(found.returnValue)===id(item)) return verifiedPoint=point;
    }
    for(let y=top+50;y<Math.min(bottom,top+620);y+=19) {
      for(let x=left+103;x<Math.min(right-28,left+1080);x+=65) {
        const found=await native('GetItemFromPoint',x,y,true,null);
        if(id(found.returnValue)===id(item)) return verifiedPoint=[x,y];
      }
    }
    throw Error('No arrange coordinate returned the seeded MIDI item');
  };
  await probe('GetItemFromPoint',['GetItemFromPoint'],'Hit-tests the first item and take at a native arrange coordinate, then checks the locked item option.',async sdk=>{
    if(!settings.observeUI) blocked('Requires the isolated Windows window observer.');
    const lock=await native('GetMediaItemInfo_Value',item,'C_LOCK');
    try {
      await native('SetMediaItemInfo_Value',item,'C_LOCK',0);
      const point=await testPoint();
      const hit=await sdk('GetItemFromPoint',...point,false,null);
      same(id(hit.returnValue),id(item),'item at coordinate');
      same(id(hit.out.takeOutOptional),id(take),'take at coordinate');
      await native('SetMediaItemInfo_Value',item,'C_LOCK',1);
      same((await sdk('GetItemFromPoint',...point,false,null)).returnValue,null,'locked item ignored');
      same(id((await sdk('GetItemFromPoint',...point,true,null)).returnValue),id(item),'locked item allowed');
      return {point,lockedOption:true};
    } finally { await native('SetMediaItemInfo_Value',item,'C_LOCK',lock); }
  });
  for(const name of ['UpdateArrange','UpdateItemInProject']) {
    await probe(name,[name],'Redraws a moved and restored item and independently hit-tests the actual arrange coordinate.',async sdk=>{
      if(!settings.observeUI) blocked('Requires the isolated Windows arrange window observer.');
      const point=await testPoint(), original=await native('GetMediaItemInfo_Value',item,'D_POSITION');
      const update=()=>sdk(name,...(name==='UpdateItemInProject'?[item]:[]));
      const hit=async()=>id((await native('GetItemFromPoint',...point,true,null)).returnValue);
      try {
        check(await native('SetMediaItemInfo_Value',item,'D_POSITION',original+20),'item moved');
        await update();
        await until(hit,v=>v!==id(item),'item left original arrange coordinate');
        check(await native('SetMediaItemInfo_Value',item,'D_POSITION',original),'restore item position');
        await update();
        await until(hit,v=>v===id(item),'item returned to arrange coordinate');
        return {point,moved:true,restored:true};
      } finally {
        await native('SetMediaItemInfo_Value',item,'D_POSITION',original);
        await native('UpdateArrange');
      }
    });
  }
  for(const name of ['TrackCtl_SetToolTip','GetTooltipWindow']) {
    await probe(name,[name],'Shows an actual tooltip and verifies the native tooltip window identity at two positions.',async sdk=>{
      if(!settings.observeUI) blocked('Requires the isolated Windows window observer.');
      const main=(await snapshot()).windows.find(w=>w.class==='REAPERwnd');
      check(main,'REAPER main window bounds');
      const [left,top]=main.rect;
      const write=name==='TrackCtl_SetToolTip'?sdk:native;
      const read=name==='GetTooltipWindow'?sdk:native;
      const marker='Native SDK tooltip probe';
      const find=async x=>(await snapshot()).windows.find(w=>w.title===marker ||
        (Math.abs(w.rect[0]-x)<30 && w.rect[2]-w.rect[0]<450 && w.rect[3]-w.rect[1]<80));
      try {
        await write('TrackCtl_SetToolTip',marker,left+150,top+210,true);
        const handle=await read('GetTooltipWindow');
        check(handle,'native tooltip handle');
        const first=await until(()=>find(left+150),Boolean,'native tooltip appears');
        await write('TrackCtl_SetToolTip',marker,left+350,top+270,true);
        const second=await until(()=>find(left+350),w=>w && w.rect[0]!==first.rect[0],'native tooltip moved');
        same(id(await read('GetTooltipWindow')),id(handle),'native tooltip window reused');
        return {first:first.rect,second:second.rect};
      } finally { await native('TrackCtl_SetToolTip','',0,0,false); }
    });
  }
  await probe('Splash_GetWnd',['Splash_GetWnd'],'Checks the documented absent-window result after the host has finished startup.',async sdk=>{
    check(await native('GetMainHwnd'),'main window opened');
    same(await sdk('Splash_GetWnd'),null,'no splash after startup');
    return {startupComplete:true,splash:null};
  });
  await probe('GSC_mainwnd',['GSC_mainwnd'],'Queries COLOR_WINDOW and compares the result with the live Windows color for the isolated stock theme.',async sdk=>{
    if(!settings.observeUI) blocked('Requires Windows system color observation.');
    const display=await until(snapshot,s=>Number.isInteger(s.windowColor),'Windows theme color');
    const got=await sdk('GSC_mainwnd',5);
    same(got,display.windowColor,'Windows COLOR_WINDOW');
    return {color:got,index:5};
  });
  await probe('Help_Set',['Help_Set'],'Writes a recognizable native help string and verifies it in the visible status controls.',async(sdk,mode)=>{
    if(!settings.observeUI) blocked('Requires native control observation.');
    const marker='SDK native help '+mode;
    try {
      await sdk('Help_Set',marker,false);
      const found=await until(snapshot,s=>s.windows.some(w=>w.help?.includes(marker)),'native help text');
      return {visible:found.windows.some(w=>w.help?.includes(marker))};
    } finally { await native('Help_Set','',false); }
  });
}

async function modalCases({track}, {probe,native,check,same,until,blocked,settings}) {
  const observed=async(name,mode)=>{
    const read=()=>reaper.fs.readText('sdk-ui.json').then(JSON.parse,()=>({}));
    return until(async()=> (await read()).events?.[name+' '+mode],Boolean,'native dialog or menu');
  };
  const requireObserver=()=>{ if(!settings.observeUI) blocked('Requires the isolated native window observer.'); };
  await probe('APITest',['APITest'],'Observes and dismisses the real host API test message.',async(sdk,mode)=>{
    requireObserver();
    await sdk('APITest');
    const dialog=await observed('APITest',mode);
    return {dialog:dialog.title};
  });
  await probe('DoActionShortcutDialog',['DoActionShortcutDialog'],'Opens shortcut editing for a native action and dismisses it without affecting its shortcut count.',async(sdk,mode)=>{
    requireObserver();
    const section=await native('SectionFromUniqueID',0);
    const command=40297, before=await native('CountActionShortcuts',section,command);
    const result=await sdk('DoActionShortcutDialog',null,section,command,-1);
    const dialog=await observed('DoActionShortcutDialog',mode);
    same(result,false,'shortcut edit cancelled');
    same(await native('CountActionShortcuts',section,command),before,'shortcut count');
    return {dialog:dialog.title,command,count:before};
  });
  await probe('EditTempoTimeSigMarker',['EditTempoTimeSigMarker'],'Opens the tempo marker dialog for a real marker and checks cancellation preserves it.',async(sdk,mode)=>{
    requireObserver();
    check(await native('SetTempoTimeSigMarker',0,-1,2,-1,-1,105,3,4,false),'seed tempo marker');
    try {
      const index=await native('FindTempoTimeSigMarker',0,2.01);
      check(index>=0,'tempo marker index');
      const before=await native('GetTempoTimeSigMarker',0,index,null,null,null,null,null,null,null);
      await sdk('EditTempoTimeSigMarker',0,index);
      const dialog=await observed('EditTempoTimeSigMarker',mode);
      same(await native('GetTempoTimeSigMarker',0,index,null,null,null,null,null,null,null),before,'tempo marker still unchanged');
      return {dialog:dialog.title,bpm:105,timeSignature:'3/4'};
    } finally {
      const index=await native('FindTempoTimeSigMarker',0,2.01);
      if(index>=0) await native('DeleteTempoTimeSigMarker',0,index);
    }
  });
  await probe('GR_SelectColor',['GR_SelectColor'],'Observes and cancels the native color dialog without changing the color.',async(sdk,mode)=>{
    requireObserver();
    const r=await sdk('GR_SelectColor',null,null);
    const dialog=await observed('GR_SelectColor',mode);
    same(r.returnValue,0,'cancelled color selection');
    return {dialog:dialog.title,selected:false};
  });
  await probe('PitchShiftSubModeMenu',['PitchShiftSubModeMenu'],'Displays the menu for an installed pitch engine and verifies dismissal preserves the selected submode.',async(sdk,mode)=>{
    requireObserver();
    let index=0;
    while(index<32 && !await native('EnumPitchShiftSubModes',index,0)) ++index;
    check(index<32,'installed pitch shifter with submodes');
    const result=await sdk('PitchShiftSubModeMenu',await native('GetMainHwnd'),100,120,index,0);
    const menu=await observed('PitchShiftSubModeMenu',mode);
    same(result,0,'preserved pitch submode');
    return {pitchMode:index,menuClass:menu.class};
  });
  await probe('ShowPopupMenu',['ShowPopupMenu'],'Observes the stock track context menu for the seeded track and dismisses it.',async(sdk,mode)=>{
    requireObserver();
    await sdk('ShowPopupMenu','track_panel',100,120,await native('GetMainHwnd'),track,0,0);
    const menu=await observed('ShowPopupMenu',mode);
    return {context:'track_panel',menuClass:menu.class};
  });
  await probe('ViewPrefs',['ViewPrefs'],'Opens and observes the native preferences for the specified page.',async(sdk,mode)=>{
    requireObserver();
    await sdk('ViewPrefs',0,'');
    const dialog=await observed('ViewPrefs',mode);
    return {dialog:dialog.title,page:0};
  });
  await probe('CalcMediaSrcLoudness',['CalcMediaSrcLoudness'],'Dry-renders an isolated WAV and reads the host loudness statistics.',async(sdk,mode)=>{
    requireObserver();
    await native('GetSetProjectInfo_String',0,'RENDER_STATS',null,false);
    const source=await native('PCM_Source_CreateFromFile',settings.directory+'/source.wav');
    try {
      same(await sdk('CalcMediaSrcLoudness',source),1,'successful loudness dry run');
      const dialog=await observed('CalcMediaSrcLoudness',mode);
      const stats=await native('GetSetProjectInfo_String',0,'RENDER_STATS',null,false);
      check(/LUFS|PEAK/i.test(stats.out.valuestrNeedBig || ''),'actual render metrics');
      return {dialog:dialog.title,stats:stats.out.valuestrNeedBig};
    } finally { await native('PCM_Source_Destroy',source); }
  });
}

async function actionCases({track,target,take}, {probe,native,check,same,id,until,blocked,settings}) {
  const snapshot=async()=>reaper.fs.readText('sdk-ui.json').then(JSON.parse,()=>({windows:[]}));
  const observe=()=>{ if(!settings.observeUI) blocked('Requires the isolated Windows window observer.'); };
  const mainMenu=async()=> (await snapshot()).windows.find(w=>w.class==='REAPERwnd')?.menu || [];
  const menuHas=(menus,label)=>menus.some(text=>text.replaceAll('&','')===label);
  await probe('AddExtensionsMainMenu',['AddExtensionsMainMenu'],'Checks the actual Extensions menu in the REAPER main menu bar.',async sdk=>{
    observe();
    const prior=menuHas(await mainMenu(),'Extensions');
    const created=await sdk('AddExtensionsMainMenu');
    const labels=await until(mainMenu,list=>menuHas(list,'Extensions'),'Extensions menu is visible');
    same(labels.filter(label=>label.replaceAll('&','')==='Extensions').length,1,'unique Extensions menu');
    return {alreadyPresent:prior,created,visible:true};
  });
  await probe('AddCustomizableMenu',['AddCustomizableMenu'],'Adds an entry-local menu with an isolated label and observes it in the real menu bar.',async(sdk,mode)=>{
    observe();
    const title='SDK Test '+mode;
    const wasPresent=menuHas(await mainMenu(),title);
    check(!wasPresent,'fixture menu title unique');
    check(await sdk('AddCustomizableMenu','testmenu'+mode,title,null,true),'install menu');
    await until(mainMenu,list=>menuHas(list,title),'custom menu in REAPER menu bar');
    return {title,visible:true};
  });
  if(settings.cases.includes('custom-menu-named-section')) await probe('custom-menu-named-section',['AddCustomizableMenu'],
    'Registers menus against an independently registered named action section and reads both options in REAPER menu customization.',async(sdk,mode)=>{
      observe();
      if(!settings.surface) blocked('The named action section requires the native fixture.');
      const callbacks=async()=> (await observerValue('state named-menus',until)).split(' ').map(Number);
      const before=await callbacks();
      const section=await observerValue('probe-section '+mode,until);
      same(section,'ReaWeb SDK Named Section','registered native section and C++ menu');
      const title='SDK Bridge Named '+mode;
      const reference='SDK C++ Named '+mode;
      check(await sdk('AddCustomizableMenu','namedsection'+mode,title,section,true),'host accepts named-section menu');
      const after=await callbacks();
      if(after.every((count,i)=>count>before[i])) return {section,title,reference,nativeInitialization:after.map((n,i)=>n-before[i])};
      const command=Number(await observerValue('probe-customize-action',until));
      if(!(command>0)) blocked('Both registrations succeed, but no independently observable native menu entry was found in the main REAPER UI.');
      await native('Main_OnCommand',command,0);
      const event=await until(async()=> (await snapshot()).events['custom-menu-named-section '+mode],Boolean,'native menu customization snapshot');
      const options=event?.menuChoices??[];
      if(!options.some(name=>name.includes(title)) || !options.some(name=>name.includes(reference)))
        blocked('The bridge and C++ accepted the registered section. '+(event?.title || 'The customization dialog')+
          ' did not expose both menus. Observed '+options.length+' customization entries.');
      return {section,title,reference,customization:true};
    });
  await probe('DeleteActionShortcut',['DeleteActionShortcut'],'Removes one known factory action shortcut in the isolated profile and observes the new count.',async(sdk,mode)=>{
    const cmd=mode==='call' ? 40044 : 40029;
    const section=await native('SectionFromUniqueID',0);
    const count=await native('CountActionShortcuts',section,cmd);
    if(!count) blocked('The isolated action has no factory keyboard shortcut.');
    const prior=await native('GetActionShortcutDesc',section,cmd,count-1,null,128);
    check(prior.returnValue,'existing shortcut');
    check(await sdk('DeleteActionShortcut',section,cmd,count-1),'remove shortcut');
    same(await native('CountActionShortcuts',section,cmd),count-1,'shortcut deleted');
    return {command:cmd,shortcut:prior.out.descOut,before:count,after:count-1};
  });
  await probe('ShowActionList',['ShowActionList'],'Opens the actual REAPER Actions window and observes its native title.',async sdk=>{
    observe();
    const section=await native('SectionFromUniqueID',0);
    await sdk('ShowActionList',section,null);
    const window=await until(async()=> (await snapshot()).windows.find(w=>/^actions(?:\b|$)/i.test(w.title)),Boolean,'Actions window visible');
    return {title:window.title};
  });
  await probe('CrossfadeEditor_OnCommand',['CrossfadeEditor_OnCommand'],'Opens the native action list via the command enumerated from the Crossfade Editor section.',async(sdk,mode)=>{
    observe();
    const section=await native('SectionFromUniqueID',32065);
    check(section,'Crossfade Editor action section');
    let command;
    for(let index=0;index<256;++index) {
      const row=await native('kbd_enumerateActions',section,index,null);
      if(!row.returnValue) break;
      const label=Object.values(row.out).find(v=>typeof v==='string') || '';
      if(/^show action list/i.test(label)) { command=row.returnValue; break; }
    }
    check(command,'Crossfade Editor action list command');
    const read=async()=> (await snapshot()).windows.find(w=>/^crossfade editor/i.test(w.title));
    const actionList=async()=> (await snapshot()).events?.['CrossfadeEditor_OnCommand '+mode];
    try {
      await native('CrossfadeEditor_Show',true);
      await until(read,Boolean,'Crossfade Editor visible');
      await sdk('CrossfadeEditor_OnCommand',command);
      const actions=await until(actionList,Boolean,'Crossfade Editor actions list opened');
      return {section:32065,command,title:actions.title};
    } finally { await native('CrossfadeEditor_Show',false); }
  });
  for(const name of ['kbd_OnMidiEvent','kbd_OnMidiList','kbd_processMidiEventActionEx']) {
    await probe(name,[name],'Executes an isolated MIDI binding for unselect-all-tracks and observes the resulting selection.',async sdk=>{
      const command=40297;
      const section=await native('SectionFromUniqueID',0);
      const count=await native('CountActionShortcuts',section,command);
      check(count>0,'isolated C# MIDI action binding');
      const event={frameOffset:0,bytes:[144,94,100]};
      await native('SetOnlyTrackSelected',track);
      try {
        if(name==='kbd_OnMidiList') {
          const list=await native('MIDI_eventlist_Create');
          try {
            await native('method',list,'AddItem',event);
            await sdk(name,list,-1);
          } finally { await native('MIDI_eventlist_Destroy',list); }
        } else if(name==='kbd_OnMidiEvent') await sdk(name,event,-1);
        else await sdk(name,event,section,null);
        await until(()=>native('CountSelectedTracks',0),n=>n===0,'MIDI-bound action fired');
        return {command,note:94,selected:0};
      } finally { await native('SetOnlyTrackSelected',track); }
    });
  }
  await probe('midi-control-binding',['StuffMIDIMessage'],'Dispatches MIDI-as-control mode through an isolated action binding.',async sdk=>{
    await native('SetOnlyTrackSelected',track);
    try {
      await sdk('StuffMIDIMessage',1,144,94,100);
      await until(()=>native('CountSelectedTracks',0),n=>n===0,'MIDI-as-control action fired');
      return {command:40297,note:94,mode:1};
    } finally { await native('SetOnlyTrackSelected',track); }
  });
  for(const name of ['EnumTrackMIDIProgramNames','EnumTrackMIDIProgramNamesEx']) {
    await probe(name,[name],'Queries a track with a JSFX and no MIDI program provider and checks its SDK no-program result.',async sdk=>{
      const args=name.endsWith('Ex')?[0,track]:[0];
      const result=await sdk(name,...args,0,null,256);
      same(result.returnValue,false,'track has no MIDI program provider');
      same(result.out.programName,'','no program name returned');
      return {provider:'seeded JSFX has no MIDI programs',available:false};
    });
  }
  for(const [prefix,object] of [['TrackFX',target],['TakeFX',take]]) {
    for(const operation of ['SetPresetByIndex','SetPreset','NavigatePresets']) {
      const name=prefix+'_'+operation;
      await probe(name,[name],'Selects or navigates installed ReaEQ presets and independently reads the program index and name.',async sdk=>{
        const args=prefix==='TrackFX' ? [object,'ReaEQ',false,-1] : [object,'ReaEQ',-1];
        const fx=await native(prefix+'_AddByName',...args);
        check(fx>=0,'installed ReaEQ');
        try {
          const read=()=>native(prefix+'_GetPresetIndex',object,fx,null);
          const readName=()=>native(prefix+'_GetPreset',object,fx,null,256);
          const count=(await read()).out.numberOfPresetsOut;
          if(count<2) blocked('Installed ReaEQ exposes fewer than two presets.');
          const setIndex=async index=>check(await native(prefix+'_SetPresetByIndex',object,fx,index),'seed preset index');
          if(operation==='SetPreset') {
            await setIndex(1);
            const preset=(await readName()).out.presetnameOut;
            check(preset,'seeded preset name');
            await setIndex(0);
            check(await sdk(name,object,fx,preset),'set preset by exact name');
          } else {
            await setIndex(0);
            check(await sdk(name,object,fx,1),'select or navigate to the next preset');
          }
          same((await read()).returnValue,1,'observed preset index');
          const current=await readName();
          check(current.returnValue,'host preset selected');
          return {presetIndex:1,presetCount:count,preset:current.out.presetnameOut};
        } finally { await native(prefix+'_Delete',object,fx); }
      });
    }
  }
  for(const name of ['GetFocusedFX','GetFocusedFX2','GetTouchedOrFocusedFX','GetTrackFromPoint','GetThingFromPoint']) {
    await probe(name,[name],'Observes a real floating JSFX window and verifies its track and FX identity through the SDK.',async sdk=>{
      observe();
      try {
        if(settings.platform==='darwin' && (name==='GetFocusedFX' || name==='GetFocusedFX2' || name==='GetTouchedOrFocusedFX'))
          await waitForMacEvaluation(ms=>new Promise(resolve=>setTimeout(resolve,ms)));
        await native('TrackFX_Show',track,0,3);
        const floating=await until(async()=>{
          const windows=(await snapshot()).windows;
          return windows.find(w=>/\btone\b/i.test(w.title));
        },Boolean,'floating JSFX window');
        if(name==='GetTrackFromPoint' || name==='GetThingFromPoint') {
          const [left,top,right,bottom]=floating.rect;
          const x=Math.floor((left+right)/2), y=Math.floor((top+bottom)/2);
          const hit= name==='GetTrackFromPoint' ? await sdk(name,x,y,null) : await sdk(name,x,y,null,256);
          same(id(hit.returnValue),id(track),'floating FX track hit');
          if(name==='GetThingFromPoint') check(hit.out.infoOut.startsWith('fx_'),'hit type '+hit.out.infoOut);
          return {screen:[x,y],track:1};
        }
        if(settings.platform==='darwin' && settings.surface) {
          await reaper.fs.writeText('sdk-observe-window.txt','focus-fixture-fx '+name,{overwrite:true});
          await until(()=>reaper.fs.readText('sdk-window-events.txt').catch(()=>''),s=>s.startsWith('focus-fixture-fx '+name+'\n'),
            'native floating FX focus action');
        }
        if(name==='GetTouchedOrFocusedFX') {
          const click=settings.platform==='darwin' && settings.surface ? await macFixtureClick('fx',until) : null;
          const r=await sdk(name,1,null,null,null,null,null);
          if(settings.platform==='darwin' && settings.surface) {
            const direct=(await observerValue('probe-review-focused-fx',until)).split(' ').map(Number);
            same([Number(r.returnValue),r.out.trackidxOut,r.out.itemidxOut,r.out.fxidxOut],direct,'focused FX matches C++ SDK');
            if(!r.returnValue) blocked('Both the bridge and the C++ SDK returned no focused track FX. '+JSON.stringify({click,direct}));
          }
          check(r.returnValue,'focused FX '+JSON.stringify(r));
          same([r.out.trackidxOut,r.out.itemidxOut,r.out.fxidxOut],[0,-1,0],'focused track FX');
          return {focusedTrack:1,fx:0};
        }
        const r=await sdk(name,null,null,null);
        if(settings.platform==='darwin' && settings.surface) {
          const tag=name==='GetFocusedFX2'?'state focused-fx2':'state focused-fx';
          const reference=(await observerValue(tag,until)).split(' ').map(Number);
          const bridge=[r.returnValue,r.out.tracknumberOut,r.out.itemnumberOut,r.out.fxnumberOut];
          same(bridge,reference,'bridge and C++ read the same focused FX');
          if(!(r.returnValue&1)) blocked('Neither the bridge nor the native C++ SDK reported the open track FX as focused.');
        }
        check(r.returnValue&1,'focused FX is on a track '+JSON.stringify(r));
        same([r.out.tracknumberOut,r.out.itemnumberOut,r.out.fxnumberOut],[1,-1,0],'focused FX identity');
        return {focusedTrack:1,fx:0};
      } finally { await native('TrackFX_Show',track,0,2); }
    });
  }
}

async function windowsCases({track,item,stop}, {probe,native,check,same,until,blocked,settings}) {
  const snapshot=async()=>reaper.fs.readText('sdk-ui.json').then(JSON.parse,()=>({windows:[],cursor:null}));
  const windowBy=async pattern=>(await snapshot()).windows.find(window=>pattern.test(window.title));
  const observe=()=>{ if (!settings.observeUI) blocked('Requires the isolated Windows window observer.'); };
  const inRange=(value,min,max)=>value>=min && value<=max;
  const awaitWindow=(pattern,label)=>until(()=>windowBy(pattern),Boolean,label);
  const awaitClosed=(pattern,label)=>until(()=>windowBy(pattern),w=>!w,label);

  await probe('adjustZoom',['adjustZoom'],'Checks the actual arrange horizontal zoom after forwarding the default center and update options.',async sdk=>{
    const old=await native('GetHZoomLevel');
    try {
      await sdk('adjustZoom',1.25,0,true,-1);
      const after=await native('GetHZoomLevel');
      check(after>old,'host zoom increased '+JSON.stringify({old,after}));
      return {old,after};
    } finally { await native('adjustZoom',old,1,true,-1); }
  });
  await probe('CSurf_OnZoom',['CSurf_OnZoom'],'Changes horizontal zoom via the control surface and reads host pixels per second.',async sdk=>{
    const old=await native('GetHZoomLevel');
    try {
      await sdk('CSurf_OnZoom',1,0);
      const after=await until(()=>native('GetHZoomLevel'),v=>v!==old,'surface zoom');
      return {old,after};
    } finally { await native('adjustZoom',old,1,true,-1); }
  });
  await probe('CSurf_OnScroll',['CSurf_OnScroll'],'Scrolls the arrange view horizontally and observes a changed left time position.',async sdk=>{
    const range=async()=> (await native('GetSet_ArrangeView2',0,false,0,0,0,0)).out;
    const original=await range();
    try {
      await native('GetSet_ArrangeView2',0,true,0,0,2,7);
      const before=await range();
      await sdk('CSurf_OnScroll',1,0);
      const after=await until(range,r=>r.start_timeInOut!==before.start_timeInOut,'arrange scroll');
      return {before,after};
    } finally {
      await native('GetSet_ArrangeView2',0,true,0,0,original.start_timeInOut,original.end_timeInOut);
    }
  });
  await probe('CSurf_OnArrow',['CSurf_OnArrow'],'Simulates a control-surface arrow key and observes a change in the arrange view.',async sdk=>{
    const read=async()=> (await native('GetSet_ArrangeView2',0,false,0,0,0,0)).out;
    const original=await read();
    try {
      await native('GetSet_ArrangeView2',0,true,0,0,2,7);
      const before=await read();
      await sdk('CSurf_OnArrow',3,false);
      const after=await until(read,r=>r.start_timeInOut!==before.start_timeInOut,'arrow scroll');
      return {before,after};
    } finally {
      await native('GetSet_ArrangeView2',0,true,0,0,original.start_timeInOut,original.end_timeInOut);
    }
  });
  await probe('CrossfadeEditor_Show',['CrossfadeEditor_Show'],'Opens the actual REAPER Crossfade Editor and closes its process-owned window.',async sdk=>{
    observe();
    const pattern=/crossfade editor/i;
    await sdk('CrossfadeEditor_Show',true);
    try {
      const opened=await awaitWindow(pattern,'Crossfade Editor visible');
      await sdk('CrossfadeEditor_Show',false);
      await awaitClosed(pattern,'Crossfade Editor closed');
      return {opened:opened.title,closed:true};
    } finally { await native('CrossfadeEditor_Show',false); }
  });
  await probe('DockWindowActivate',['DockWindowActivate'],'Switches between tabs in the same Docker and observes the native MIDI editor become visible.',async(sdk,mode)=>{
    observe();
    if(!settings.surface) blocked('Requires the native observer to place the independent MIDI editor in the test Docker.');
    await native('SelectAllMediaItems',0,false);
    await native('SetMediaItemSelected',item,true);
    await native('Main_OnCommand',40153,0);
    let editor=await until(()=>native('MIDIEditor_GetActive'),Boolean,'MIDI editor opened');
    const request='sdk-observe-window.txt';
    const dockId=async()=>{
      const current=await native('MIDIEditor_GetActive');
      if(!current) return -1;
      editor=current;
      return (await native('DockIsChildOfDock',editor,null)).returnValue;
    };
    const visible=async()=> (await snapshot()).midiEditorVisible;
    try {
      await reaper.fs.writeText(request,'dock-midi '+mode,{overwrite:true});
      const dock=await until(dockId,v=>v>=0,'MIDI editor dock index');
      await native('DockWindowAdd','self','SDK fixture dock tab',dock,true);
      await until(visible,v=>v===false,'MIDI editor hidden by another tab');
      await sdk('DockWindowActivate',editor);
      await until(visible,Boolean,'MIDI editor visible after selection');
      return {dock,tabActivated:true};
    } finally {
      await reaper.fs.writeText(request,'',{overwrite:true});
      if(await reaper.window.isDocked()) await native('DockWindowRemove','self');
      const active=await native('MIDIEditor_GetActive');
      if(active) await native('MIDIEditor_OnCommand',active,2);
    }
  });
  await probe('dock-own-window',['DockWindowActivate'],
    'Activates the calling Web window and observes the other tab become hidden.',async(sdk,mode)=>{
      observe();
      if(!settings.surface) blocked('The MIDI Editor tab requires the native observer.');
      await native('SelectAllMediaItems',0,false);
      await native('SetMediaItemSelected',item,true);
      await native('Main_OnCommand',40153,0);
      const request='sdk-observe-window.txt';
      const dockedEditor=async()=>{
        const editor=await native('MIDIEditor_GetActive');
        const dock=editor ? (await native('DockIsChildOfDock',editor,null)).returnValue : -1;
        return dock>=0 ? {editor,dock} : null;
      };
      const visible=async()=> (await snapshot()).midiEditorVisible;
      try {
        await reaper.fs.writeText(request,'dock-midi '+mode,{overwrite:true});
        const {editor,dock}=await until(dockedEditor,Boolean,'MIDI editor docked');
        await native('DockWindowAdd','self','SDK owned dock tab',dock,true);
        await native('DockWindowActivate',editor);
        await until(visible,Boolean,'MIDI tab visible');
        await sdk('DockWindowActivate','self');
        await until(visible,v=>v===false,'owned Web tab active');
        return {dock,ownTabActive:true};
      } finally {
        await reaper.fs.writeText(request,'',{overwrite:true});
        if(await reaper.window.isDocked()) await native('DockWindowRemove','self');
        const editor=await native('MIDIEditor_GetActive');
        if(editor) await native('MIDIEditor_OnCommand',editor,2);
      }
    });
  for (const name of ['ShowConsoleMsg','ClearConsole']) {
    await probe(name,[name],'Reads a unique marker from the native ReaScript console and verifies the clear operation.',async (sdk,mode)=>{
      observe();
      const pattern=/^ReaScript console output$/i;
      const write=name==='ShowConsoleMsg'?sdk:native;
      const clear=name==='ClearConsole'?sdk:native;
      const message='SDK acceptance '+mode+' '+name;
      await write('ShowConsoleMsg',message+'\n');
      try {
        await until(()=>windowBy(pattern),w=>w?.console?.includes(message),'console content');
        await clear('ClearConsole');
        await until(()=>windowBy(pattern),w=>!w?.console?.includes(message),'cleared console');
        return {message,cleared:true};
      } finally { await native('ClearConsole'); }
    });
  }
  await probe('GetMousePosition',['GetMousePosition'],'Compares native SDK screen coordinates with the Windows cursor position.',async sdk=>{
    observe();
    const display=await until(snapshot,s=>Boolean(s.cursor),'Windows cursor snapshot');
    const actual=await sdk('GetMousePosition',null,null);
    same([actual.out.xOut,actual.out.yOut],display.cursor,'cursor screen position');
    return {cursor:display.cursor};
  });
  await probe('OpenColorThemeFile',['OpenColorThemeFile'],'Loads a second bundled REAPER theme file and reads the actual active theme path.',async sdk=>{
    if (!(await reaper.fs.stat('sdk-other.ReaperThemeZip')).exists) blocked('The seed installation has no second official theme to load.');
    const previous=await native('GetLastColorThemeFile');
    try {
      const path=settings.directory+'/sdk-other.ReaperThemeZip';
      check(await sdk('OpenColorThemeFile',path),'load alternate color theme');
      const actual=await native('GetLastColorThemeFile');
      check(actual.replaceAll('\\','/').endsWith('/sdk-other.ReaperThemeZip'),'active theme path '+actual);
      return {theme:'sdk-other.ReaperThemeZip'};
    } finally { if(previous) await native('OpenColorThemeFile',previous); }
  });
  await probe('ThemeLayout_SetLayout',['ThemeLayout_SetLayout'],'Changes the track panel layout to an installed entry and reads back the override.',async sdk=>{
    const section='tcp';
    const read=i=>native('ThemeLayout_GetLayout',section,i,null,256);
    const original=(await read(-1)).out.nameOut;
    let candidate;
    for(const index of [0,1,2]) {
      const label=(await read(index)).out.nameOut;
      if(label && label!==original) { candidate=label; break; }
    }
    if(!candidate) blocked('The loaded theme has no distinct named track panel layout.');
    try {
      check(await sdk('ThemeLayout_SetLayout',section,candidate),'set track panel layout');
      same((await read(-1)).out.nameOut,candidate,'track panel layout readback');
      return {original,changed:candidate};
    } finally { await native('ThemeLayout_SetLayout',section,original); }
  });
  await probe('WDL_VirtualWnd_ScaledBlitBG',['WDL_VirtualWnd_ScaledBlitBG'],'Scales an owned bitmap into a clipped destination and checks its native pixels.',async sdk=>{
    const source=await native('LICE_CreateBitmap',0,2,2);
    const dest=await native('LICE_CreateBitmap',0,5,5);
    const color=0xff345678;
    try {
      await native('LICE_Clear',source,color);
      await native('LICE_Clear',dest,0);
      const reported=await sdk('WDL_VirtualWnd_ScaledBlitBG',dest,source,1,1,3,3,1,1,3,3,1,0);
      check(typeof reported==='boolean','SDK return type');
      const inside=await native('LICE_GetPixel',dest,2,2);
      const outside=await native('LICE_GetPixel',dest,0,0);
      same(inside>>>0,color,'inside the scaled region');
      same(outside>>>0,0,'outside the scaled region');
      return {inside:inside>>>0,outside:outside>>>0,reported};
    } finally {
      await native('LICE__Destroy',source);
      await native('LICE__Destroy',dest);
    }
  });
  await probe('wdl-background-margins',['WDL_VirtualWnd_ScaledBlitBG'],
    'Composites a themed background with native margins and additive blending, then reads the resulting pixels.',async sdk=>{
      const source=await native('LICE_CreateBitmap',0,5,5);
      const dest=await native('LICE_CreateBitmap',0,5,5);
      try {
        await native('LICE_Clear',source,0xff102030);
        await native('LICE_Clear',dest,0xff010203);
        const returned=await sdk('WDL_VirtualWnd_ScaledBlitBG',dest,
          {bitmap:source,margins:[2,2,2,2],outside:[1,1,1,1],alphaFlags:65535},0,0,5,5,1,1,3,3,1,1);
        const pixel=async(x,y)=>(await native('LICE_GetPixel',dest,x,y))>>>0;
        same((await pixel(2,2))&0xffffff,0x112233,'additive RGB');
        same(await pixel(0,0),0xff010203,'untouched corner');
        return {pixel:await pixel(2,2),returned};
      } finally {
        await native('LICE__Destroy',source);
        await native('LICE__Destroy',dest);
      }
    });
  await probe('OpenMediaExplorer',['OpenMediaExplorer'],'Previews a specific file in Media Explorer and reads the actual previewed filename.',async(sdk,mode)=>{
    const path='explorer-effect-'+mode+'.wav';
    await reaper.fs.writeBinary(path,await reaper.fs.readBinary('source.wav'));
    check(await sdk('OpenMediaExplorer',settings.directory+'/'+path,true),'host Media Explorer window returned');
    const read=()=>native('MediaExplorerGetLastPlayedFileInfo',null,1024,null,null,null,null,null,null,null,null,512);
    await until(read,r=>r.returnValue && (r.out.filenameOut||'').endsWith(path),'previewed custom WAV');
    return {file:path,play:true};
  });
  await probe('MediaExplorerGetLastPlayedFileInfo',['MediaExplorerGetLastPlayedFileInfo'],'Previews a known WAV and reads its filename and timing from the native output parameters.',async sdk=>{
    check(await native('OpenMediaExplorer',settings.directory+'/source.wav',true),'open and play in Media Explorer');
    const read=()=>sdk('MediaExplorerGetLastPlayedFileInfo',null,1024,null,null,null,null,null,null,null,null,512);
    const r=await until(read,r=>r.returnValue && (r.out.filenameOut||'').endsWith('source.wav'),'last previewed WAV');
    check(Number.isFinite(r.out.selstartOut) && r.out.selendOut>=r.out.selstartOut,'native preview extent');
    return {file:'source.wav',mode:r.out.filemodeOut,selection:[r.out.selstartOut,r.out.selendOut]};
  });
  for(const name of ['Audio_Quit','Audio_Init','Audio_IsPreBuffer']) {
    await probe(name,[name],'Uses the isolated audio configuration and reads the active device state before and after host driver transitions.',async sdk=>{
      const driver=async()=> (await native('GetAudioDeviceInfo','MODE',null,256)).returnValue;
      await stop();
      if(name==='Audio_IsPreBuffer') {
        same(await sdk(name),0,'no pre-buffer with transport stopped');
        return {transport:'stopped',preBuffer:0};
      }
      try {
        const close=name==='Audio_Quit'?sdk:native;
        const open=name==='Audio_Init'?sdk:native;
        check(await driver(),'isolated audio driver');
        await close('Audio_Quit');
        await until(driver,result=>!result,'audio driver closed');
        await open('Audio_Init');
        await until(driver,Boolean,'audio driver reopened');
        return {closed:true,reopened:true};
      } finally { await native('Audio_Init'); }
    });
  }
  await probe('TrackList_UpdateAllExternalSurfaces',['TrackList_UpdateAllExternalSurfaces'],'Observes the native surface callback from the host for a marked track volume.',async sdk=>{
    if(!settings.surface) blocked('Requires the SDK control-surface observer.');
    const path='surface.txt';
    const read=()=>reaper.fs.readText(path).catch(()=>'');
    const before=await read();
    const original=await native('GetMediaTrackInfo_Value',track,'D_VOL');
    try {
      await native('SetMediaTrackInfo_Value',track,'D_VOL',.6713);
      await sdk('TrackList_UpdateAllExternalSurfaces');
      const result=await until(read,s=>s.slice(before.length).includes('volume 0.671300'),'external surface volume');
      return {volume:.6713,callbacks:result.slice(before.length).trim().split('\n').length};
    } finally { await native('SetMediaTrackInfo_Value',track,'D_VOL',original); }
  });
  for(const name of ['kbd_RunCommandThroughHooks','GetToggleCommandStateThroughHooks']) {
    await probe(name,[name],'Observes an actual installed C++ action hook and its return or toggle state.',async sdk=>{
      if(!settings.surface) blocked('Requires the SDK action hook fixture.');
      const command=await native('NamedCommandLookup','_REAWEBSDKFIXTUREACTION');
      check(command>0,'native extension action identifier');
      const section=await native('SectionFromUniqueID',0);
      const read=()=>reaper.fs.readText('surface.txt').catch(()=>'');
      const before=await read();
      if(name==='kbd_RunCommandThroughHooks') {
        check(await sdk(name,section,command,66,27,2,null),'action hook consumed invocation');
        const log=(await read()).slice(before.length);
        for(const line of ['command '+command,'value 66','hardware 27','relative 2']) check(log.includes(line),'hook values '+log);
        return {command,value:66,hardware:27,relativeMode:2};
      }
      const old=await sdk(name,section,command);
      check(inRange(old,0,1),'extension toggle state');
      await native('KBD_OnMainActionEx',command,0,0,0,null,0);
      same(await sdk(name,section,command),1-old,'extension toggle changed');
      return {before:old,after:1-old};
    });
  }
}

async function observedCases({track,item,take}, {probe,native,check,same,until,delay,blocked,settings}) {
  const requireObserver=()=>{
    if(!settings.surface) blocked('Requires the native window and action observer extension.');
  };
  await probe('control-surface-touch',['CSurf_GetTouchState'],
    'Reads both volume-touch states supplied by the independently registered native control surface.',
    async sdk=>{
      requireObserver();
      try {
        for(const touched of [false,true,false]) {
          await reaper.fs.writeText('sdk-touch.txt',touched?'1':'0',{overwrite:true});
          const prior=(await reaper.fs.readText('surface.txt')).length;
          same(await sdk('CSurf_GetTouchState',track,0),touched,'host-reported volume touch');
          const result=(await reaper.fs.readText('surface.txt')).slice(prior);
          check(result.includes('touchquery '+Number(touched)),'native surface was queried');
        }
        return {volumeTouch:[false,true,false]};
      } finally { await reaper.fs.writeText('sdk-touch.txt','0',{overwrite:true}); }
    });
  const observe=async(tag,field,act)=>{
    const path='sdk-observe-window.txt';
    const read=async()=>{
      const text=await reaper.fs.readText('sdk-window-events.txt').catch(()=>'');
      const [active,numbers]=text.trim().split(/\r?\n/);
      if(active!==tag || !numbers) return {};
      const [windows,paint,layout]=numbers.split(/\s+/).map(Number);
      return {windows,paint,layout};
    };
    try {
      await reaper.fs.writeText(path,tag,{overwrite:true});
      await until(read,r=>r.windows>0,'process-owned native windows attached');
      let idle=await read(), quiet=false;
      for(let i=0;i<8 && !quiet;++i) {
        await delay(145);
        const next=await read();
        quiet=next[field]===idle[field];
        idle=next;
      }
      check(quiet,'quiet native '+field+' baseline');
      await act();
      const observed=await until(read,r=>r[field]>idle[field],'SDK native '+field+' event');
      return {windows:observed.windows,before:idle[field],after:observed[field],event:field};
    } finally { await reaper.fs.writeText(path,'',{overwrite:true}); }
  };
  await probe('update_disk_counters',['update_disk_counters'],'Reports known I/O byte counts and compares the actual native Performance Meter readout.',async sdk=>{
    if(!settings.observeUI) blocked('Requires observation of the native Performance Meter.');
    const source=await native('PCM_Source_CreateFromFile',settings.directory+'/source.wav');
    check(source,'owned PCM source');
    const section=await native('SectionFromUniqueID',0);
    const action=40240;
    const label=await native('kbd_getTextFromCmd',action,section);
    const read=async()=>{
      const r=await reaper.fs.readText('sdk-ui.json').then(JSON.parse,()=>({windows:[]}));
      return r.windows.find(w=>/performance meter/i.test(w.title));
    };
    let shown=false;
    try {
      check(/performance meter/i.test(label),'stock Performance Meter action');
      await native('Main_OnCommand',action,0);
      shown=true;
      await until(read,Boolean,'Performance Meter is visible');
      const window=await until(read,w=>w?.disk?.length>0,'Native Performance Meter disk totals');
      const baseline=JSON.stringify(window.disk);
      let changed;
      for(let i=0;i<8 && !changed;++i) {
        await sdk('update_disk_counters',1048576,2097152);
        await delay(160);
        const current=(await read())?.disk;
        if(current?.length && JSON.stringify(current)!==baseline) changed=current;
      }
      check(changed,'native read/write counter changed');
      return {before:window.disk,after:changed,readBytesPerCall:1048576,writeBytesPerCall:2097152};
    } finally {
      if(shown) await native('Main_OnCommand',action,0);
      await native('PCM_Source_Destroy',source);
    }
  });
  await probe('ThemeLayout_RefreshAll',['ThemeLayout_RefreshAll'],'Records native layout messages after refreshing REAPER theme layouts.',async(sdk,mode)=>{
    requireObserver();
    return observe('main theme-'+mode,'layout',()=>sdk('ThemeLayout_RefreshAll'));
  });
  await probe('DockWindowRefresh',['DockWindowRefresh'],'Records actual host layout messages while refreshing a visible native Docker.',async(sdk,mode)=>{
    requireObserver();
    const macOS=settings.platform==='darwin';
    if(macOS) await waitForMacEvaluation(delay);
    let openedEditor=false;
    try {
      await native('DockWindowAdd','self','SDK fixture Docker refresh',0,true);
      await until(()=>reaper.window.isDocked(),Boolean,'fixture in Docker');
      if(macOS) {
        await native('SetMediaItemSelected',item,true);
        await native('Main_OnCommand',40153,0);
        await until(()=>native('MIDIEditor_GetActive'),Boolean,'fixture MIDI editor');
        openedEditor=true;
        same(await observerValue('dock-midi',until),'docked','native control tab is present');
        await native('DockWindowActivate','self');
        await delay(160);
        const observed=await observerValue('dock-invalidate setup hierarchy',until);
        if(observed!=='unavailable' || await observerValue('dock-invalidate setup',until)!=='unavailable') {
          const read=async()=> (await observerValue('dock-invalidate read',until)).split(' ').map(Number);
          const before=await read();
          await delay(160);
          same(await read(),before,'quiet AppKit Docker baseline');
          await sdk('DockWindowRefresh');
          await delay(180);
          const bridge=await read();
          await cppReference('dock-refresh',until,delay);
          await delay(180);
          const reference=await read();
          const grew=(next,prior)=>next.some((value,index)=>value>prior[index]);
          if(!grew(bridge,before) && !grew(reference,bridge))
            blocked('Visible Web Docker tab did not invalidate the monitored AppKit controls through either path. '+JSON.stringify({before,bridge,reference}));
          check(grew(bridge,before) && grew(reference,bridge),'both bridge and C++ invalidate the Web Docker tab');
          check(await reaper.window.isDocked(),'Web Docker tab remains docked');
          return {before,bridge,reference};
        }
      }
      let r;
      try { r=await observe('main docker-'+mode,'paint',()=>sdk('DockWindowRefresh')); }
      catch(error) {
        if(settings.platform!=='darwin' || !error.message.startsWith('SDK native paint event')) throw error;
        const reference=await cppReference('dock-refresh',until,delay);
        if(!reference.paint && !reference.layout)
          blocked('The docked window emits no monitored SWELL paint/layout messages through either path. '+JSON.stringify(reference));
        throw Error('C++ Docker reference produced a paint or layout event. '+JSON.stringify(reference));
      }
      check(await reaper.window.isDocked(),'window remains docked');
      return r;
    } finally {
      if(macOS) await observerValue('dock-invalidate stop',until);
      if(await reaper.window.isDocked()) await native('DockWindowRemove','self');
      if(openedEditor) {
        const editor=await native('MIDIEditor_GetActive');
        if(editor) await native('MIDIEditor_OnCommand',editor,2);
      }
    }
  });
  if(settings.cases.includes('dock-own-window-refresh-effect')) await probe('dock-own-window-refresh-effect',['DockWindowRefreshForHWND'],
    'Observes native paint after refreshing a docked Web window and compares the identical HWND in C++.',async(sdk,mode)=>{
      requireObserver();
      if(settings.platform==='darwin') await waitForMacEvaluation(delay);
      try {
        if(settings.platform!=='win32') await reaper.window.setTitle('SDK own refresh');
        await native('DockWindowAdd','self','SDK own refresh',0,true);
        await until(()=>reaper.window.isDocked(),Boolean,'fixture in Docker');
        if(settings.platform==='darwin') {
          const read=async()=> (await observerValue('dock-invalidate read',until)).split(' ').map(Number);
          await delay(400);
          try {
            if(await observerValue('dock-invalidate setup own',until)==='unavailable')
              blocked('Cannot monitor the docked Web content and its parent.');
            const start=await read();
            await delay(200);
            const idle=await read();
            await sdk('DockWindowRefreshForHWND','self');
            await delay(200);
            const bridge=await read();
            const reference=await cppReference('dock-own-refresh '+mode,until,delay);
            await delay(200);
            const end=await read();
            const result={start,idle,bridge,reference,end};
            const grew=(a,b)=>a.some((v,i)=>b[i]>v);
            if(reference.status!=='called'||grew(start,idle)||!grew(idle,bridge)||!grew(bridge,end))
              blocked('No isolated invalidation after both calls. '+JSON.stringify(result));
            return result;
          } finally {await observerValue('dock-invalidate stop',until);}
        }
        let bridge;
        try { bridge=await observe('dock-own-watch '+mode,'paint',()=>sdk('DockWindowRefreshForHWND','self')); }
        catch(error) { if(!error.message.startsWith('SDK native paint event')) throw error; }
        const reference=await cppReference('dock-own-refresh '+mode,until,delay);
        if(reference.status!=='called') blocked('The native observer could not resolve the docked Web window for C++ comparison.');
        if(!bridge && !reference.paint)
          blocked('Neither the bridge nor C++ produced a monitored native paint event for the unchanged Docker.');
        check(bridge && reference.paint>0,'both bridge and C++ trigger a paint '+JSON.stringify({bridge,reference}));
        return {bridge,reference};
      } finally { if(await reaper.window.isDocked()) await native('DockWindowRemove','self'); }
    });
  if(settings.cases.includes('DockWindowRefresh-cocoa')) await probe('DockWindowRefresh-cocoa',['DockWindowRefresh'],
    'Counts AppKit invalidations and Metal draws of the native Docker tab after bridge and C++ refreshes.',async sdk=>{
      requireObserver();
      await waitForMacEvaluation(delay);
      const read=async()=> (await observerValue('dock-invalidate read',until)).split(' ').map(Number);
      try {
        await native('SetMediaItemSelected',item,true);
        await native('Main_OnCommand',40153,0);
        const editor=await until(()=>native('MIDIEditor_GetActive'),Boolean,'fixture MIDI editor');
        same(await observerValue('dock-midi',until),'docked','fixture MIDI editor docked');
        await until(async()=> (await native('DockIsChildOfDock',editor,null)).returnValue>=0,Boolean,'native MIDI editor docked');
        await native('DockWindowAdd','self','SDK fixture Docker refresh',0,true);
        await until(()=>reaper.window.isDocked(),Boolean,'fixture in Docker');
        same(await observerValue('dock-activate-midi',until),'docked','native tab activated in the fixture docker');
        await delay(250);
        const start=await observerValue('dock-invalidate setup',until);
        if(start==='unavailable') blocked('No native Docker tab control was available to observe.');
        const before=await read();
        same(await read(),before,'idle Docker tab invalidation count');
        await sdk('DockWindowRefresh');
        await delay(180);
        const after=await read();
        await sdk('DockWindowRefresh');
        await delay(180);
        const repeated=await read();
        await cppReference('dock-refresh',until,delay);
        await delay(180);
        const reference=await read();
        const observations={before,after,repeated,reference};
        if([after,repeated,reference].every(count=>count.every((value,index)=>value===before[index])))
          blocked('Neither the bridge nor C++ SDK invalidated or drew the monitored native tab control.');
        const grew=(a,b)=>a.some((value,index)=>value<b[index]);
        check(grew(before,after) && grew(after,repeated) && grew(repeated,reference),
          'repeated Docker invalidations or draws '+JSON.stringify(observations));
        return {counters:['appKitInvalidations','metalDraws'],...observations};
      } finally {
        await observerValue('dock-invalidate stop',until);
        if(await reaper.window.isDocked()) await native('DockWindowRemove','self');
        const active=await native('MIDIEditor_GetActive');
        if(active) await native('MIDIEditor_OnCommand',active,2);
      }
    });
  await probe('track-item-dirty-repaint',['MarkTrackItemsDirty'],
    'Observes repaint after marking an actual project item or track dirty with the SDK.',
    async(sdk,mode)=>{
      requireObserver();
      return observe('main dirty-'+mode,'paint',()=>sdk('MarkTrackItemsDirty',mode==='call'?track:null,
        mode==='call'?null:item));
    });
  if(settings.cases.includes('track-item-dirty-state')) await probe('track-item-dirty-state',['MarkTrackItemsDirty'],
    'Measures project change accounting after marking a track or item in an isolated saved project.',async(sdk,mode)=>{
      const path=settings.directory+'/dirty-state-'+mode+'.rpp';
      await native('Main_SaveProjectEx',0,path,8);
      const dirty=()=>native('IsProjectDirty',0);
      const count=()=>native('GetProjectStateChangeCount',0);
      const before={dirty:await dirty(),count:await count()};
      same(before.dirty,0,'saved fixture is clean');
      await delay(150);
      same(await count(),before.count,'quiet project state counter');
      await sdk('MarkTrackItemsDirty',mode==='call'?track:null,mode==='call'?null:item);
      const after={dirty:await dirty(),count:await count()};
      if(after.dirty===before.dirty && after.count===before.count) {
        if(settings.platform==='win32' && settings.surface) {
          await cppReference(mode==='call'?'dirty-track':'dirty-item',until,delay);
          const reference={dirty:await dirty(),count:await count()};
          if(reference.dirty!==before.dirty || reference.count!==before.count)
            throw Error('Project state changed after the native C++ call only '+JSON.stringify({before,after,reference}));
          blocked('Both the bridge and native C++ left the saved project dirty flag and state count unchanged.');
        }
        blocked('The isolated project dirty flag and state count did not change.');
      }
      return {before,after};
    });
  for(const [caseName,useItem] of [['track-item-dirty-native-cache',false],['track-item-dirty-native-cache-item',true]]) {
    if(!settings.cases.includes(caseName)) continue;
    await probe(caseName,['MarkTrackItemsDirty'],
    'Reads two separate track cache flags before and after bridge and C++ invalidation.',async sdk=>{
      requireObserver();
      const other=await native('GetTrack',0,1);
      const read=async()=> (await observerValue('state dirty',until)).split(' ').map(Number);
      for(const subject of [track,other])
        check((await native('GetTrackStateChunk',subject,null,65536,true)).returnValue,'build native track state');
      const before=await read();
      if(before.some(value=>value<0)) blocked('The measured host track cache flags are unavailable.');
      if(before.some(value=>value!==0)) blocked('The host retained a dirty track cache before the call: '+JSON.stringify(before));
      same(await read(),[0,0],'unchanged control cache flags');
      await sdk('MarkTrackItemsDirty',useItem?null:track,useItem?item:null);
      const after=await read();
      same(after,[1,0],'only the bridge target track cache was dirtied');
      await cppReference(useItem?'dirty-reference-item':'dirty-reference-track',until,delay);
      const reference=await read();
      same(reference,[1,1],'native C++ dirtied the second track cache');
      return {before,after,reference,argument:useItem?'item':'track'};
    });
  }
  if(settings.cases.includes('track-item-dirty-hit-test')) await probe('track-item-dirty-hit-test',['MarkTrackItemsDirty'],
    'Tests a hit at the former location of an item moved with UI refresh disabled.', async(sdk,mode)=>{
      const point=(await reaper.fs.readText('sdk-arrange-point.txt').catch(()=>'')).trim().split(/\s+/).map(Number);
      if(point.length!==2 || point.some(n=>!Number.isFinite(n))) blocked('No visible native arrange point on the fixture item.');
      const main=await until(async()=>{
        const snapshot=await reaper.fs.readText('sdk-ui.json').then(JSON.parse,()=>({windows:[]}));
        return snapshot.windows.find(window=>window.class==='REAPERwnd');
      },Boolean,'native arrange window geometry');
      const [,,right,bottom]=main.rect;
      await reaper.window.setSize(250,160);
      await reaper.window.setPosition(right-310,bottom-220);
      const hit=async()=> (await native('GetItemFromPoint',...point,true,null)).returnValue?.handle===item.handle;
      if(!await hit()) blocked('The original point is no longer over the fixture item.');
      const original=await native('GetMediaItemInfo_Value',item,'D_POSITION');
      try {
        check(await native('SetMediaItemPosition',item,original+100,false),'move fixture item without UI refresh');
        if(!await hit()) blocked('The old arrange point already stopped hitting the moved item before MarkTrackItemsDirty.');
        await sdk('MarkTrackItemsDirty',mode==='call'?track:null,mode==='call'?null:item);
        const after=await hit();
        if(!after) return {originalPoint:point,hitBefore:true,hitAfter:false};
        await cppReference(mode==='call'?'dirty-track':'dirty-item',until,delay);
        if(!await hit()) throw Error('Only the direct C++ SDK call cleared the old hit target.');
        blocked('The old hit target remained after both the bridge and the native C++ call.');
      } finally {
        await native('SetMediaItemPosition',item,original,true);
        await native('UpdateArrange');
      }
    });
  if(settings.cases.includes('screenset-registered-focus')) await probe('screenset-registered-focus',['screenset_updateLastFocus'],
    'Observes the host retaining the last focus window from two native screenset registrations.',async sdk=>{
      requireObserver();
      const read=()=>observerValue('state last-focus',until);
      try {
        await native('SetMediaItemSelected',item,true);
        await native('Main_OnCommand',40153,0);
        const midi=await until(()=>native('MIDIEditor_GetActive'),Boolean,'open MIDI editor');
        await native('TrackFX_Show',track,0,3);
        const fx=await until(()=>native('TrackFX_GetFloatingWindow',track,0),Boolean,'floating native FX');
        same(await observerValue('focus-register',until),'registered','two screenset windows registered');
        await cppReference('focus-midi',until,delay);
        const before=await read();
        if(before!=='midi') blocked('Native C++ did not store the registered MIDI window: '+before);
        same(await read(),before,'unchanged focus control');
        await sdk('screenset_updateLastFocus',fx);
        const afterFx=await read();
        await sdk('screenset_updateLastFocus',midi);
        const afterMidi=await read();
        await cppReference('focus-fx',until,delay);
        const reference=await read();
        if(reference!=='fx' && afterFx===reference) blocked('Both the bridge and native C++ left the floating FX window unstored: '+reference);
        same([afterFx,afterMidi,reference],['fx','midi','fx'],'registered host screenset focus changes');
        return {before,afterFx,afterMidi,reference};
      } finally {
        same(await observerValue('focus-unregister',until),'unregistered','screenset windows unregistered');
        await native('TrackFX_Show',track,0,2);
        const active=await native('MIDIEditor_GetActive');
        if(active) await native('MIDIEditor_OnCommand',active,2);
      }
    });
  if(settings.cases.includes('mac-live-cursor-context')) await probe('mac-live-cursor-context',['GetCursorContext'],
    'Moves Cocoa focus between the native track and arrange views and reads the live SDK cursor context.',async sdk=>{
      requireObserver();
      await waitForMacEvaluation(delay);
      const results=[];
      for(const [view,expected] of [['track',0],['arrange',1],['track',0]]) {
        const reference=Number(await observerValue('focus-context '+view,until));
        const bridge=await sdk('GetCursorContext');
        if(reference!==expected && reference===bridge) blocked('Native focus and SDK both returned '+reference+' for '+view+'.');
        same([reference,bridge],[expected,expected],'live cursor context for '+view);
        results.push({view,reference,bridge});
      }
      return results;
    });
  if(settings.cases.includes('mac-audio-input-channel')) await probe('mac-audio-input-channel',['GetInputChannelName'],
    'Reads the first active CoreAudio input channel name through the bridge and native C++ SDK.',async sdk=>{
      requireObserver();
      const count=await native('GetNumAudioInputs');
      const name=await sdk('GetInputChannelName',0);
      const reference=await observerValue('state audio-input',until);
      same(reference,count+' '+(name||'<empty>'),'CoreAudio input matches native C++');
      if(count===0) blocked('Bridge and C++ both found zero CoreAudio input channels and no name for index 0.');
      check(name?.length,'configured CoreAudio input channel name');
      return {count,index:0,name};
    });
  if(settings.cases.includes('UpdateTimeline-update-hook')) await probe('UpdateTimeline-update-hook',['UpdateTimeline'],
    'Checks the synchronous SDK update hook after refreshing the native arrange view and ruler.',async sdk=>{
      requireObserver();
      const read=async()=>Number(await observerValue('state update-hook',until));
      const before=await read();
      if(!Number.isInteger(before)) blocked('Native update hook registration is unavailable.');
      same(await read(),before,'idle control emits no update hook');
      await sdk('UpdateTimeline');
      const after=await read();
      await sdk('UpdateTimeline');
      const repeated=await read();
      await cppReference('timeline',until,delay);
      const reference=await read();
      if(before===after && after===repeated && repeated===reference) blocked('The bridge and C++ did not trigger an update hook in this host state.');
      same([after,repeated,reference],[before+1,before+2,before+3],'timeline update hooks');
      return {before,after,repeated,reference};
    });
  if(settings.cases.includes('screenset_updateLastFocus')) await probe('screenset_updateLastFocus',['screenset_updateLastFocus'],
    'Checks the restored focus after saving and reloading a window set with and without the SDK call.',async(sdk,mode)=>{
      requireObserver();
      if(settings.platform==='darwin') await waitForMacEvaluation(delay);
      const section=await native('SectionFromUniqueID',0);
      const actions=[];
      for(let start=0;start<5000 && actions.length<2;start+=100) {
        const match=await reaper.native.run('const found=[]; for(let i=input.start;i<input.start+100;++i) {const row=kbd_enumerateActions(input.section,i,null); if(!row.returnValue)break; const title=Object.values(row.out).find(v=>typeof v==="string")||""; const lower=title.toLowerCase(); if(lower.includes("window set") && (lower.includes("save")||lower.includes("load")) && ["#01","#1"," 01"," 1"].some(end=>lower.endsWith(end))) found.push({id:row.returnValue,title});} return found;',
          {section,start});
        actions.push(...match);
      }
      const save=actions.find(row=>/save/i.test(row.title));
      const load=actions.find(row=>/load/i.test(row.title));
      if(!save || !load) blocked('The host did not expose both window set slot 1 actions.');
      const request='sdk-observe-window.txt';
      const mark=async tag=>{
        await reaper.fs.writeText(request,tag,{overwrite:true});
        const read=async()=>{
          const [seen,,focus]=(await reaper.fs.readText('sdk-window-events.txt').catch(()=>'')).trim().split(/\r?\n/);
          return seen===tag ? focus : undefined;
        };
        return until(read,Boolean,'native focus snapshot');
      };
      await native('SetMediaItemSelected',item,true);
      await native('Main_OnCommand',40153,0);
      await until(()=>native('MIDIEditor_GetActive'),Boolean,'open MIDI editor');
      try {
        await native('TrackFX_Show',track,0,3);
        await until(()=>native('TrackFX_GetFloatingWindow',track,0),Boolean,'floating native FX');
        if(settings.platform==='darwin') {
          const focus=await mark('focus-fx preflight '+mode);
          if(focus!=='fx') {
            const click=await macFixtureClick('fx',until);
            await cppReference('focus-fx',until,delay);
            const reference=await mark('screenset preflight '+mode);
            if(reference!=='fx') blocked('The floating FX window exists, but the fixture cannot give it observable focus. '+JSON.stringify({focus,click,reference}));
          }
        }
        const round=async(variant,operation)=>{
          if(settings.platform==='darwin') await macFixtureClick('fx',until);
          same(await mark('focus-fx '+variant+' '+mode),'fx','floating FX window focused');
          if(settings.platform==='darwin') await macFixtureClick('midi',until);
          same(await mark('focus-midi '+variant+' '+mode),'midi','MIDI editor focused');
          same(await mark('focus-main '+variant+' '+mode),'main','main window focused');
          await operation();
          await native('Main_OnCommand',save.id,0);
          await delay(250);
          same(await mark('focus-main restore '+variant+' '+mode),'main','focus moved before load');
          await native('Main_OnCommand',load.id,0);
          await delay(250);
          return mark('screenset '+variant+' '+mode);
        };
        const control=await round('control',async()=>{});
        const restored=await round('tested',async()=>{
          const fx=await native('TrackFX_GetFloatingWindow',track,0);
          check(fx,'floating FX window before updating last focus');
          await sdk('screenset_updateLastFocus',fx);
        });
        const reference=await round('reference',()=>cppReference('focus-fx',until,delay));
        if(reference!==restored) throw Error('Focus differs after a native C++ call '+JSON.stringify({control,restored,reference}));
        if(restored===control)
          blocked('The saved window set restored '+restored+' in all three rounds: control, bridge, and native C++.');
        return {control,restored,reference,save:save.id,load:load.id};
      } finally {
        await reaper.fs.writeText(request,'',{overwrite:true});
        await native('TrackFX_Show',track,0,2);
        const active=await native('MIDIEditor_GetActive');
        if(active) await native('MIDIEditor_OnCommand',active,2);
      }
    });
  if(settings.cases.includes('MIDI_RefreshEditors-source-callback')) await probe('MIDI_RefreshEditors-source-callback',['MIDI_RefreshEditors'],
    'Observes the synchronous refresh callback on a controlled source that forwards to the host MIDI source.', async sdk=>{
      requireObserver();
      const initial=await observerValue('midi-callback setup',until);
      if(initial==='unavailable') blocked('Unable to attach the MIDI callback observation source.');
      const read=async()=>Number(await observerValue('midi-callback sample',until));
      try {
        const before=await read();
        check(Number.isInteger(before),'native MIDI callback count');
        same(await read(),before,'idle MIDI source unchanged');
        await sdk('MIDI_RefreshEditors',take);
        const after=await read();
        same(after,before+1,'one documented refresh callback completed');
        same(await read(),after,'untouched MIDI source remains unchanged');
        await sdk('MIDI_RefreshEditors',take);
        const repeated=await read();
        same(repeated,after+1,'second refresh callback completed');
        await cppReference('midi-callback',until,delay);
        const reference=await read();
        same(reference,repeated+1,'native C++ completed the same callback');
        return {before,after,repeated,reference,callback:'PCM_SOURCE_EXT_REFRESH_EDITORS'};
      } finally {
        same(await observerValue('midi-callback remove',until),'unavailable','original MIDI source restored');
      }
    });
  const eventList=async hwnd=>{
    if((await native('MIDIEditor_GetMode',hwnd))!==1) {
      const section=await native('SectionFromUniqueID',32060);
      let command;
      for(let i=0;i<320 && !command;++i) {
        const row=await native('kbd_enumerateActions',section,i,null);
        if(!row.returnValue) break;
        const label=Object.values(row.out).find(v=>typeof v==='string') || '';
        if(/^(mode|view):.*event list/i.test(label)) command=row.returnValue;
      }
      check(command,'native event list action');
      check(await native('MIDIEditor_OnCommand',hwnd,command),'switch to native event list');
      hwnd=await until(async()=>{
        const next=await native('MIDIEditor_GetActive');
        return next && (await native('MIDIEditor_GetMode',next))===1 ? next : null;
      },Boolean,'native event list is active');
    }
    return hwnd;
  };
  if(settings.cases.includes('midi-refresh-native-list')) await probe('midi-refresh-native-list',['MIDI_RefreshEditors'],
    'Reads the Windows list-view control directly and tests whether refreshing adds the pending MIDI event.',async(sdk,mode)=>{
      requireObserver();
      await native('SetMediaItemSelected',item,true);
      await native('SetActiveTake',take);
      await native('Main_OnCommand',40153,0);
      const editor=await until(()=>native('MIDIEditor_GetActive'),Boolean,'open MIDI editor');
      const request='sdk-observe-window.txt';
      let added=false,sequence=0;
      const count=async()=>{
        const tag='midi-list '+mode+' '+(++sequence);
        await reaper.fs.writeText(request,tag,{overwrite:true});
        return until(async()=>{
          const [seen,,rows]=(await reaper.fs.readText('sdk-window-events.txt').catch(()=>'')).trim().split(/\r?\n/);
          return seen===tag && rows!==undefined ? Number(rows) : null;
        },rows=>rows!==null,'native MIDI list row count');
      };
      try {
        await eventList(editor);
        const baseline=await count();
        if(baseline<0) blocked('The MIDI event list exposes no visible Windows list-view control.');
        check(await native('MIDI_InsertNote',take,false,false,120,240,0,67,93,true),'insert MIDI note with sorting deferred');
        added=true;
        const before=await count();
        if(before>baseline) blocked('The actual Windows list view already displayed the inserted event before either refresh call.');
        same(before,baseline,'list row count stays at its baseline');
        await sdk('MIDI_RefreshEditors',take);
        const after=await count();
        if(after>before) return {baseline,before,after};
        await cppReference('midi',until,delay);
        const reference=await count();
        if(reference>after) throw Error('The direct C++ call alone changed the list row count '+JSON.stringify({before,after,reference}));
        blocked('The actual Windows list view did not change after either refresh call.');
      } finally {
        await reaper.fs.writeText(request,'',{overwrite:true});
        const active=await native('MIDIEditor_GetActive');
        if(active) await native('MIDIEditor_OnCommand',active,2);
        if(added) await native('MIDI_DeleteNote',take,0);
        await native('MIDI_Sort',take);
      }
    });
  await probe('MIDI_RefreshEditors',['MIDI_RefreshEditors'],'Checks native MIDI editor refresh against the event list and its window updates.',async(sdk,mode)=>{
    await native('SetMediaItemSelected',item,true);
    await native('SetActiveTake',take);
    await native('Main_OnCommand',40153,0);
    let hwnd=await until(()=>native('MIDIEditor_GetActive'),Boolean,'MIDI editor HWND');
    let added=false;
    try {
      hwnd=await eventList(hwnd);
      const count=()=>native('MIDIEditor_GetSetting_int',hwnd,'list_cnt');
      const initial=await count();
      check(initial>=0,'native event list count');
      if(settings.surface) {
        const row=async()=> (await native('MIDIEditor_GetSetting_str',hwnd,'list_0',null,512)).out.bufOut;
        check(await native('MIDI_InsertNote',take,false,false,120,240,0,66,93,false),'seed the event list');
        added=true;
        await until(row,entry=>/msg=90425D/i.test(entry),'fixture pitch F-sharp in the event list');
        const bytes=(await native('MIDI_GetAllEvts',take,null,4096)).out.bufOutNeedBig;
        const data=new DataView(Uint8Array.from(bytes).buffer);
        let edited=0;
        for(let i=0;i+9<=data.byteLength;) {
          const len=data.getInt32(i+5,true);
          check(len>=0 && i+9+len<=data.byteLength,'valid SDK MIDI buffer');
          if(len===3 && [0x80,0x90].includes(bytes[i+9]) && bytes[i+10]===66) {
            bytes[i+10]=67;
            ++edited;
          }
          i+=9+len;
        }
        same(edited,2,'note on and off were rewritten');
        check(await native('MIDI_SetAllEvts',take,bytes,bytes.length),'update the underlying MIDI data');
        const before=await row();
        if(/msg=90425D/i.test(before)) {
          await sdk('MIDI_RefreshEditors',take);
          const after=await until(row,entry=>/msg=90435D/i.test(entry),'editor displays the changed note');
          return {before,after};
        }
        let update;
        try { update=await observe('midi refresh-'+mode,'paint',()=>sdk('MIDI_RefreshEditors',take)); }
        catch(error) {
          if(settings.platform!=='win32' || !error.message.startsWith('SDK native paint event ')) throw error;
          const reference=await cppReference('midi',until,delay);
          if(reference.paint) throw Error('Only the native C++ call produced an editor paint '+JSON.stringify(reference));
          blocked('The event list updated before the call. Neither bridge nor native C++ produced a separate paint ('+
            reference.windows+' native windows watched).');
        }
        const after=await row();
        check(/msg=90435D/i.test(after),'updated event list has the fixture note');
        return {before,after,update};
      }
      check(await native('MIDI_InsertNote',take,false,false,120,240,0,67,93,true),'insert deferred note');
      added=true;
      const before=await count();
      same(before,initial,'event list still shows its previous count');
      await sdk('MIDI_RefreshEditors',take);
      const after=await until(count,v=>v>before,'MIDI editor event list updated');
      const row=await native('MIDIEditor_GetSetting_str',hwnd,'list_'+before,null,512);
      check(row.returnValue && /msg=90435D/i.test(row.out.bufOut),'inserted G4 note with velocity 93 appears');
      return {before,after,note:67,velocity:93};
    } finally {
      const editor=await native('MIDIEditor_GetActive');
      if(editor) await native('MIDIEditor_OnCommand',editor,2);
      if(added) await native('MIDI_DeleteNote',take,0);
      await native('MIDI_Sort',take);
    }
  });
  await probe('kbd_ProcessActionsMenu',['kbd_ProcessActionsMenu'],'Reads native menu contents and action-state changes after processing.',async(sdk,mode)=>{
    requireObserver();
    const command=await native('NamedCommandLookup','_REAWEBSDKFIXTUREACTION');
    check(command>0,'native registered menu action');
    const section=await native('SectionFromUniqueID',0);
    const request='sdk-observe-window.txt';
    const signal=async text=>{
      for(let i=0;;++i) {
        try { return await reaper.fs.writeText(request,text,{overwrite:true}); }
        catch(error) {
          if(error.code!=='FILE_IO'||i===10) throw error;
          await delay(19);
        }
      }
    };
    const inspect=async tag=>{
      await signal(tag);
      const lines=await until(async()=> (await reaper.fs.readText('sdk-menu-items.txt').catch(()=>'')).trim().split(/\r?\n/),
        rows=>rows[0]===tag && rows.at(-1)==='end','actual native menu inventory');
      return lines.slice(1,-1).map(line=>{
        const [role,id,flags,label]=line.split('\t');
        return {role:Number(role),id:Number(id),checked:(Number(flags)&8)!==0,label};
      });
    };
    let reset;
    try {
      {
        const placeholder=2998;
        const actionRows=async tag=>(await inspect(tag)).filter(row=>row.role===0);
        const entries=await actionRows('menu actions prepare '+mode);
        const exists=(rows,id)=>rows.some(row=>row.id===id);
        if(exists(entries,placeholder) && exists(entries,command)) {
          const before=await actionRows('menu actions control '+mode);
          check(exists(before,command),'stale action stays present in the control');
          const menu=await native('GetContextMenu',0);
          check(menu,'action context menu');
          await sdk('kbd_ProcessActionsMenu',menu,section);
          const after=await actionRows('menu actions after '+mode);
          check(exists(after,placeholder),'actions placeholder retained');
          const prepared=await actionRows('menu actions prepare ref '+mode);
          check(exists(prepared,command),'reset stale action for reference');
          const reference=await actionRows('menu reference 0 actions '+mode);
          same(exists(after,command),exists(reference,command),'stale action parity with native C++');
          if(exists(after,command)) blocked('Neither call removed the stale item after the actions placeholder.');
          return {placeholder,staleAction:command,controlRetained:true,bridgeRemoved:true,referenceRemoved:true};
        }
      }
      if(settings.platform==='win32') {
        const fixtures=async tag=>(await inspect(tag)).find(entry=>entry.role===0 && entry.id===command);
        const fixture=await fixtures('menu fixture prepare '+mode);
        if(fixture) {
          const state=()=>native('GetToggleCommandStateThroughHooks',section,command);
          if(await state()!==1) {
            reset=()=>native('KBD_OnMainActionEx',command,0,0,0,null,0);
            await reset();
          }
          same(await state(),1,'toggle action enabled');
          same(fixture.checked,false,'inserted item starts unchecked');
          const menu=await native('GetContextMenu',0);
          check(menu,'fixture context menu');
          const eventLog=()=>reaper.fs.readText('surface.txt');
          const offset=(await eventLog()).length;
          await sdk('kbd_ProcessActionsMenu',menu,section);
          const queried=(await eventLog()).slice(offset).includes('togglequery 1.');
          const tested=await fixtures('menu fixture snapshot '+mode);
          // The snapshot command does not rebuild or process the menu.
          check(tested,'inserted menu item after bridge processing');
          const prepared=await fixtures('menu fixture prepare reference '+mode);
          same(prepared?.checked,false,'C++ fixture starts unchecked');
          const referenceOffset=(await eventLog()).length;
          const reference=await fixtures('menu reference 0 '+mode);
          const referenceQueried=(await eventLog()).slice(referenceOffset).includes('togglequery 1.');
          check(reference,'inserted menu item after native C++ processing');
          if(tested.checked!==reference.checked || queried!==referenceQueried)
            throw Error('Menu state differs '+JSON.stringify({tested:tested.checked,queried,reference:reference.checked,referenceQueried}));
          if(!tested.checked && !queried) blocked('The isolated native toggle item was present, but neither route checked it or queried its state.');
          return {role:0,before:false,after:tested.checked,queried,referenceQueried};
        }
      }
      const entries=await inspect('menu '+mode+' before');
      const fixture=entries.find(entry=>entry.id===command) ||
        entries.find(entry=>entry.id===40771 && /track grouping enabled/i.test(entry.label));
      if(!fixture) blocked('The native context menus contain neither the extension fixture nor the stock track grouping toggle.');
      const getState=()=>fixture.id===command ? native('GetToggleCommandStateThroughHooks',section,fixture.id) :
        native('GetToggleCommandStateEx',0,fixture.id);
      const toggle=()=>native('KBD_OnMainActionEx',fixture.id,0,0,0,null,0);
      const previous=await getState();
      check(previous===0 || previous===1,'valid scope for the known menu action');
      const expected=fixture.checked ? 0 : 1;
      if(previous!==expected) { await toggle(); reset=toggle; }
      same(await getState(),expected,'fixture action toggle');
      const menu=await native('GetContextMenu',fixture.role);
      check(menu,'native context menu');
      const eventLog=()=>reaper.fs.readText('surface.txt');
      const quiet=await eventLog();
      await delay(150);
      const beforeCall=await eventLog();
      check(quiet===beforeCall,'quiet native menu query baseline');
      await sdk('kbd_ProcessActionsMenu',menu,section);
      const events=(await eventLog()).slice(beforeCall.length);
      const matches=entry=>entry.role===fixture.role && entry.id===fixture.id;
      const changed=(await inspect('menu '+mode+' after')).find(matches);
      const queries=events.split(/\r?\n/).map(line=>line.split(' '));
      const queried=queries.some(([event,id])=>fixture.id===command ? event==='togglequery' :
        event==='menu-query' && Number(id)===fixture.id);
      if(queried) return {role:fixture.role,label:fixture.label,queriedAction:fixture.id,
        before:fixture.checked,after:changed?.checked??null};
      if(changed?.checked!==Boolean(expected)) {
        const referenceStart=(await eventLog()).length;
        const reference=(await inspect('menu reference '+fixture.role+' '+mode)).find(matches);
        const referenceEvents=(await eventLog()).slice(referenceStart);
        const actionsInMenu=new Set(entries.filter(entry=>entry.role===fixture.role).map(entry=>entry.id));
        const queriedActions=queries.filter(([event,id])=>event==='menu-query' && actionsInMenu.has(Number(id)) &&
          referenceEvents.split(/\r?\n/).includes(event+' '+id)).map(([,id])=>Number(id));
        if(queriedActions.length) return {role:fixture.role,queriedActions:[...new Set(queriedActions)]};
        if(reference?.checked===changed?.checked)
          blocked('The direct C++ SDK reference and the bridge both leave the checked state at '+String(changed?.checked)+' for '+fixture.label+'.');
      }
      same(changed?.checked,Boolean(expected),'native menu check state');
      return {role:fixture.role,label:fixture.label,before:fixture.checked,after:changed.checked};
    } finally {
      if(reset) await reset();
      await inspect('menu actions remove '+mode);
      if(settings.platform==='win32') {
        await inspect('menu fixture remove '+mode);
      }
      await signal('');
    }
  });
  await probe('midi-input-activity',['GetInputActivityLevel'],'Tests the documented MIDI input activity mode using an isolated virtual-keyboard note.',async sdk=>{
    const note=70;
    const recent=()=>native('MIDI_GetRecentInputEvent',0,null,256,null,null,null,null);
    try {
      await native('StuffMIDIMessage',0,0x90,note,97);
      const event=await until(recent,r=>r.out?.bufOut?.[0]===0x90 && r.out.bufOut[1]===note && r.out.bufOut[2]===97,
        'native virtual MIDI input event');
      const device=event.out.devIdxOut&0xffff;
      check(device>=0 && device<256,'recognized virtual MIDI device '+event.out.devIdxOut);
      const selector=4096+device*32;
      await native('StuffMIDIMessage',0,0x80,note,0);
      const idle=await until(()=>native('GetInputActivityLevel',selector),level=>Number.isFinite(level)&&(level<=-120||level===0),'MIDI input quiescent');
      let active=idle;
      for(let i=0;i<12 && active<=idle+.01;++i) {
        await native('StuffMIDIMessage',0,0x90,note,97);
        await delay(45);
        active=await sdk('GetInputActivityLevel',selector);
      }
      check(active>idle+.01,'virtual MIDI activity rose '+JSON.stringify({device,selector,idle,active}));
      return {device,selector,idle,active};
    } finally { await native('StuffMIDIMessage',0,0x80,note,0); }
  });
  for(const name of ['midi_init','midi_reinit']) {
    await probe(name,[name],'Observes the configured output before and after the native MIDI routine.',async(sdk,mode)=>{
      if(settings.midiLoopback && Number.isInteger(settings.midiOutput)) {
        const index=settings.midiOutput;
        const output=await native('GetMIDIOutputName',index,null,256);
        same(output.out.nameout,settings.jackMidi?'ReaWeb SDK Loopback:fixture_in':'ReaWeb SDK Loopback',
          'only the isolated MIDI output may be used');
        const read=async()=> (await reaper.fs.readText('sdk-midi-loopback.txt').catch(()=>'')).trim()
          .split(/\r?\n/).filter(line=>line==='158 71 91').length;
        const send=()=>native('SendMIDIMessageToHardware',index,[158,71,91],3);
        if(settings.midiEnableOnDemand) {
          check(await native('Audio_IsRunning'),'audio engine remains active');
          const prior=await read();
          await send();
          await delay(310);
          if((await read())!==prior) blocked('The temporary output already sends while disabled.');
          await reaper.fs.writeText('sdk-midi-config-request.txt',String(index),{overwrite:true});
          const reply=await until(()=>reaper.fs.readText('sdk-midi-config-result.txt').catch(()=>''),Boolean,'fixture config result');
          if(reply.trim()!=='enabled') blocked('Could not stage the isolated output: '+reply.trim());
          await send();
          await delay(310);
          if((await read())!==prior) blocked('The host opened the port automatically after setting the preference.');
          same(name==='midi_init'?await sdk(name,-1,index):await sdk(name),null,'normal SDK return');
          await send();
          const observed=await until(read,count=>count>prior,'temporary MIDI port received bytes after device init');
          return {index,whileDisabled:0,whileConfiguredBeforeInit:0,afterInit:observed-prior};
        }
        try {
          const prior=await read();
          await send();
          const initial=await until(read,count=>count>prior,'enabled output sent before shutdown');
          await native('Audio_Quit');
          await delay(180);
          await send();
          await delay(270);
          const whileClosed=await read();
          if(whileClosed!==initial) blocked('The output still sent after Audio_Quit. A closed initial device state was not established.');
          same(name==='midi_init'?await sdk(name,-1,index):await sdk(name),null,'normal SDK return');
          await send();
          const reopened=await until(read,count=>count>whileClosed,'CoreMIDI destination received after reopen');
          return {index,atStartup:initial-prior,whileClosed:whileClosed-initial,afterReopen:reopened-whileClosed};
        } finally { await native('Audio_Init'); }
      }
      if(settings.platform && settings.platform!=='win32') {
        same(name==='midi_init'?await sdk(name,-1,-1):await sdk(name),null,'native MIDI routine returned normally');
        blocked('The routine returned normally. The isolated profile has no instrumented MIDI device to verify a reopen.');
      }
      const query=async phase=>{
        const token=name+' '+mode+' '+phase;
        await reaper.fs.writeText('sdk-midi-query.txt',token,{overwrite:true});
        const lines=await until(async()=> (await reaper.fs.readText('sdk-midi-reply.txt').catch(()=>'' )).trim().split(/\r?\n/),
          rows=>rows[0]===token && rows.length>1,'independent WinMM MIDI observation');
        return lines[1];
      };
      try {
        await native('Audio_Quit');
        const before=await query('before');
        if(before!=='0') blocked('The software synth is unavailable for a clean WinMM device-open observation: '+before);
        const present=async()=> (await native('GetMIDIOutputName',0,null,256)).returnValue;
        const reportedBefore=await present();
        const result=name==='midi_init'?await sdk(name,-1,0):await sdk(name);
        same(result,null,'native MIDI routine returned normally');
        const after=await query('after');
        const reportedAfter=await present();
        if(after!=='4' && (reportedBefore||!reportedAfter))
          blocked('The routine returned normally, but WinMM returned '+after+
            ' for the shared synth and REAPER device presence was unchanged. Reopening cannot be independently attributed.');
        return {winmm:[before,after],hostPresence:[reportedBefore,reportedAfter],device:'Microsoft GS Wavetable Synth'};
      } finally { await native('Audio_Init'); }
    });
  }
  for(const [label,name,extra] of [
    ['osc-action-shortcut','CSurf_OnOscControlMessage',[]],
    ['osc-action-shortcut2','CSurf_OnOscControlMessage2',['']],
  ]) {
    await probe(label,[name],'Learns a stock REAPER action shortcut and verifies the CSurf callback dispatches it.',async sdk=>{
      requireObserver();
      if(!settings.observeUI) blocked('Requires native shortcut dialog observation.');
      const command=40297;
      const section=await native('SectionFromUniqueID',0);
      const shortcuts=()=>native('CountActionShortcuts',section,command);
      if(!(await shortcuts())) {
        await reaper.fs.writeText('sdk-osc-learn.txt','learn SDK fixture address',{overwrite:true});
        check(await native('DoActionShortcutDialog',await native('GetMainHwnd'),section,command,-1),'learned fixture OSC address');
      }
      check((await shortcuts())>0,'registered OSC shortcut');
      await native('SetOnlyTrackSelected',track);
      try {
        await sdk(name,'/reaweb-sdk/test-action',1,...extra);
        await until(()=>native('CountSelectedTracks',0),count=>count===0,'OSC shortcut executed');
        return {command,address:'/reaweb-sdk/test-action',selection:0};
      } finally { await native('SetOnlyTrackSelected',track); }
    });
  }
  for(const [label,name,extra] of [
    ['osc-track-mute-shortcut','CSurf_OnOscControlMessage',[]],
    ['osc-track-mute-shortcut2','CSurf_OnOscControlMessage2',['']],
  ]) {
    if(!settings.cases.includes(label)) continue;
    await probe(label,[name],'Routes a learned OSC shortcut to the actual track-mute action and observes track state.',async sdk=>{
      requireObserver();
      if(!settings.observeUI) blocked('Requires native shortcut-dialog observation.');
      const section=await native('SectionFromUniqueID',0);
      let command=0;
      for(const id of [6,40280]) {
        const label=await native('kbd_getTextFromCmd',id,section);
        if(/^Track:.*(?:toggle mute|mute\/unmute).*track/i.test(label)) { command=id; break; }
      }
      check(command>0,'find the stock track mute action');
      const binding=async()=>{
        const count=await native('CountActionShortcuts',section,command);
        for(let i=0;i<count;++i) {
          const desc=await native('GetActionShortcutDesc',section,command,i,null,256);
          if(Object.values(desc.out).some(value=>typeof value==='string' && value.includes('/reaweb-sdk/test-action'))) return true;
        }
        return false;
      };
      if(!(await binding())) {
        await reaper.fs.writeText('sdk-osc-learn.txt','learn SDK fixture address',{overwrite:true});
        check(await native('DoActionShortcutDialog',await native('GetMainHwnd'),section,command,-1),'learn dedicated mute mapping');
      }
      check(await binding(),'exact OSC mute shortcut is present');
      await native('SetOnlyTrackSelected',track);
      const read=()=>native('GetMediaTrackInfo_Value',track,'B_MUTE');
      const before=await read();
      try {
        await sdk(name,'/reaweb-sdk/test-action',1,...extra);
        const after=await until(read,value=>value!==before,'OSC mapped track mute changes');
        await native('SetMediaTrackInfo_Value',track,'B_MUTE',before);
        same(await observerValue('probe-osc-mute-shortcut '+(extra.length?2:1),until),'called','C++ OSC callback');
        const cpp=await until(read,value=>value!==before,'C++ OSC mapped track mute changes');
        same(after,cpp,'bridge mute state equals direct C++');
        return {command,before,after,cpp,route:'learned OSC action'};
      } finally { await native('SetMediaTrackInfo_Value',track,'B_MUTE',before); }
    });
  }
  for(const [label,name,reference,extra] of [
    ['osc-track-direct','CSurf_OnOscControlMessage','version1',[]],
    ['osc-track-direct2','CSurf_OnOscControlMessage2','version2',['']],
    ['osc-track-direct-configured','CSurf_OnOscControlMessage','version1',[]],
    ['osc-track-direct2-configured','CSurf_OnOscControlMessage2','version2',['']],
  ]) {
    if(!settings.cases.includes(label)) continue;
    await probe(label,[name],'Compares the OSC mute pattern across bridge, C++ and the host pattern dispatcher.',async(sdk,mode)=>{
      requireObserver();
      const read=()=>native('GetMediaTrackInfo_Value',track,'B_MUTE');
      const set=value=>native('SetMediaTrackInfo_Value',track,'B_MUTE',value);
      const before=await read();
      try {
        const address='/track/1/mute';
        await set(0);
        if(label.endsWith('-configured')) {
          if(!settings.oscPatternFixture) blocked('Requires the receive-only OSC fixture.');
          await reaper.fs.writeText('sdk-osc-pattern.txt',label+' '+mode,{overwrite:true});
          await until(read,value=>value===1,'receive-only surface handled the local UDP mute packet');
          await set(0);
        }
        await sdk(name,address,1,...extra);
        await delay(140);
        const bridge=await read();
        await set(0);
        same(await observerValue('probe-osc-pattern '+reference,until),'called','C++ control-surface entry');
        await delay(140);
        const cpp=await read();
        same(bridge,cpp,'bridge and native OSC mute state');
        await set(0);
        same(await observerValue('probe-osc-pattern local',until),'called','C++ default OSC pattern dispatcher');
        const local=await until(read,value=>value===1,'native default-pattern dispatcher muted the track');
        if(!cpp) {
          if(label.endsWith('-configured')) blocked('A configured OSC surface handled the local UDP packet (mute=1). The bridge and C++ CSurf entry left the same address at 0 without a learned binding. Native OscLocalMessageToHost also set mute to 1.');
          blocked('Bridge and C++ control-surface entry left /track/1/mute at 0 without a learned binding. Native OscLocalMessageToHost changed it to 1 using the default pattern.');
        }
        return {address,bridge,cpp,local,configured:label.endsWith('-configured')};
      } finally { await set(before); }
    });
  }
}

async function projectCases({track,target,stop}, {probe,native,check,near,same,id,until,settings}) {
  await probe('Main_openProject',['Main_openProject'],'Imports an isolated track template via the official SDK path argument and checks the inserted track.',async(sdk,mode)=>{
    const name='SDK imported '+mode;
    const file='sdk-template-'+mode+'.RTrackTemplate';
    await reaper.fs.writeText(file,'<TRACK\nNAME "'+name+'"\nVOLPAN 0.625 0 -1 -1 1\n>\n');
    const oldCount=await native('CountTracks',0);
    try {
      await sdk('Main_openProject',settings.directory+'/'+file);
      same(await native('CountTracks',0),oldCount+1,'template added one track');
      for(let i=0;i<=oldCount;++i) {
        const other=await native('GetTrack',0,i);
        if((await native('GetTrackName',other,null,256)).out.bufOut!==name) continue;
        near(await native('GetMediaTrackInfo_Value',other,'D_VOL'),.625,'template volume');
        return {name,volume:.625};
      }
      throw Error('Template track name not observed');
    } finally {
      for(let i=(await native('CountTracks',0))-1;i>=0;--i) {
        const other=await native('GetTrack',0,i);
        if((await native('GetTrackName',other,null,256)).out.bufOut===name) await native('DeleteTrack',other);
      }
    }
  });
  for(const name of ['GetMixerScroll','SetMixerScroll']) {
    await probe(name,[name],'Moves the leftmost visible mixer track through a populated mixer and compares returned project track handles.',async sdk=>{
      const mixer=40078;
      const shown=Boolean(await native('GetToggleCommandState',mixer));
      const count=await native('CountTracks',0);
      try {
        if(!shown) await native('Main_OnCommand',mixer,0);
        for(let i=count;i<26;++i) await native('InsertTrackAtIndex',i,false);
        const destination=await native('GetTrack',0,8);
        const write=name==='SetMixerScroll' ? sdk : native;
        const read=name==='GetMixerScroll' ? sdk : native;
        await native('SetMixerScroll',track);
        const before=await native('GetMixerScroll');
        const moved=await write('SetMixerScroll',destination);
        const after=await read('GetMixerScroll');
        check(moved && after && id(after)!==id(before),'mixer scroll changed');
        same(id(after),id(moved),'leftmost mixer track');
        return {before:await native('GetMediaTrackInfo_Value',before,'IP_TRACKNUMBER'),
                after:await native('GetMediaTrackInfo_Value',after,'IP_TRACKNUMBER')};
      } finally {
        for(let i=(await native('CountTracks',0))-1;i>=count;--i) await native('DeleteTrack',await native('GetTrack',0,i));
        if(!shown) await native('Main_OnCommand',mixer,0);
      }
    });
  }
  for(const name of ['Track_GetPeakInfo','Track_GetPeakHoldDB']) {
    await probe(name,[name],'Measures a known steady WAV on the actual REAPER mixer and verifies its meter response.',async sdk=>{
      await stop();
      const peakItem=await native('AddMediaItemToTrack',target);
      const peakTake=await native('AddTakeToMediaItem',peakItem);
      const source=await native('PCM_Source_CreateFromFile',settings.directory+'/source.wav');
      const oldCursor=await native('GetCursorPosition');
      const oldRepeat=await native('GetSetRepeat',-1);
      try {
        check(await native('SetMediaItemTake_Source',peakTake,source),'attach steady WAV');
        check(await native('SetMediaItemLength',peakItem,.5,true),'WAV item length');
        await native('SetEditCurPos',0,false,false);
        await native('GetSetRepeat',0);
        await native('OnPlayButton');
        const read=()=>name==='Track_GetPeakInfo' ? sdk(name,target,0) : sdk(name,target,0,false);
        const last=await until(read,v=>name==='Track_GetPeakInfo' ? v>.1 && v<.4 : v>-.3 && v<-.05,'mixer meter reached sample amplitude');
        await stop();
        if(name==='Track_GetPeakHoldDB') {
          await until(()=>native('Track_GetPeakInfo',target,0),v=>v<.001,'audio meter settled');
          await sdk(name,target,0,true);
          await until(()=>native(name,target,0,false),v=>v<last-.01,'peak hold cleared');
        }
        return {meter:last,referenceAmplitude:.25};
      } finally {
        await stop();
        await native('DeleteTrackMediaItem',target,peakItem);
        await native('SetEditCurPos',oldCursor,false,false);
        await native('GetSetRepeat',oldRepeat);
      }
    });
  }
  await probe('GetTempoMatchPlayRate',['GetTempoMatchPlayRate'],'Measures a half-second WAV and checks the tempo-matched rate and bar fraction.',async sdk=>{
    const fixture=(await reaper.fs.stat('tempo-loop.wav')).exists?'tempo-loop.wav':'source.wav';
    const source=await native('PCM_Source_CreateFromFile',settings.directory+'/'+fixture);
    try {
      const result=await sdk('GetTempoMatchPlayRate',source,1,0,1,null,null);
      check(result.returnValue,'tempo match '+JSON.stringify(result));
      const {rateOut,targetlenOut}=result.out;
      check(rateOut>0 && targetlenOut>0,'time match outputs');
      near(rateOut*targetlenOut,.5,'matched rate and source duration');
      same(await native('TimeMap2_timeToQN',0,targetlenOut),1,'matched quarter note');
      return {rate:rateOut,length:targetlenOut};
    } finally { await native('PCM_Source_Destroy',source); }
  });
  await probe('TrackList_AdjustWindows',['TrackList_AdjustWindows'],'Applies a pending track panel height override and reads the resulting window height.',async sdk=>{
    const key='I_HEIGHTOVERRIDE', initial=await native('GetMediaTrackInfo_Value',track,key);
    const height=()=>native('GetMediaTrackInfo_Value',track,'I_TCPH');
    try {
      const before=await height();
      const next=Math.round(before)+37;
      await native('SetMediaTrackInfo_Value',track,key,next);
      await sdk('TrackList_AdjustWindows',false);
      const after=await until(height,v=>v===next,'track panel height refreshed');
      return {before,after};
    } finally {
      await native('SetMediaTrackInfo_Value',track,key,initial);
      await native('TrackList_AdjustWindows',false);
    }
  });
  for(const name of ['Dock_UpdateDockID','GetConfigWantsDock','DockGetPosition']) {
    await probe(name,[name],'Writes an entry-local Docker preference and checks its effect on the actual native dock.',async(sdk,mode)=>{
      const ident='acceptance'+mode;
      if(name==='DockGetPosition') {
        const result=await sdk(name,0);
        check(Number.isInteger(result) && result>=0 && result<=4,'standard docker position');
        same(await sdk(name,50),-1,'invalid docker slot');
        return {dock:0,position:result};
      }
      const write=name==='Dock_UpdateDockID' ? sdk : native;
      const read=name==='GetConfigWantsDock' ? sdk : native;
      await write('Dock_UpdateDockID',ident,2);
      const preference=await read('GetConfigWantsDock',ident);
      same(preference,2,'entry-local Docker preference');
      return {dock:preference};
    });
  }
  await probe('GetLastTouchedTrack',['GetLastTouchedTrack'],'Touches a different track using the host surface path and reads the project track returned by the SDK.',async sdk=>{
    await native('SetOnlyTrackSelected',target);
    try {
      await native('CSurf_OnTrackSelection',target);
      const known=await sdk('GetLastTouchedTrack');
      same(id(known),id(target),'last touched track');
      return {track:2};
    } finally { await native('SetOnlyTrackSelected',track); }
  });
  await probe('Menu_GetHash',['Menu_GetHash'],'Reads the installed File menu hash and distinguishes it from a menu with no entries.',async sdk=>{
    const selected=await sdk('Menu_GetHash','Main file',0,null,256);
    check(selected.returnValue && selected.out.hashOut,'File menu hash');
    same((await sdk('Menu_GetHash','Main file',0,null,256)).out.hashOut,selected.out.hashOut,'stable menu hash');
    const empty=await sdk('Menu_GetHash','REAWEB_NONEXISTENT',0,null,256);
    check(!empty.returnValue || empty.out.hashOut!==selected.out.hashOut,'File menu hash differs from an empty menu');
    return {menu:'Main file',hash:selected.out.hashOut};
  });
  await probe('PromptForAction',['PromptForAction'],'Opens the native action selector, polls without selection and verifies the document-owned session closes.',async sdk=>{
    let opened=false;
    try {
      check(await sdk('PromptForAction',1,40297,0)>=0,'open action selector');
      opened=true;
      same(await sdk('PromptForAction',0,0,0),0,'no action chosen');
      await sdk('PromptForAction',-1,0,0);
      opened=false;
      const error=await native('PromptForAction',0,0,0).then(()=>null,error=>error);
      same(error?.code,'INVALID_HANDLE','no active action-selector session');
      return {initialCommand:40297,selected:0,closed:true};
    } finally { if(opened) await native('PromptForAction',-1,0,0); }
  });
}
