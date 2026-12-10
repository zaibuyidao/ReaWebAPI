const completed = {call:new Set(),run:new Set()};
const native = reaper.native;
const registrySamples = {};
function auditValue(value) {
  if (typeof value==='string') return value.length<=220 ? value : {textPrefix:value.slice(0,160),length:value.length};
  if (Array.isArray(value)) return value.length<=12 ? value.map(auditValue)
    : {arrayLength:value.length,prefix:value.slice(0,4).map(auditValue)};
  if (!value || typeof value!=='object') return value;
  if (Object.hasOwn(value,'handle')) return {handle:true};
  return Object.fromEntries(Object.entries(value).slice(0,25).map(([key,item])=>[key,auditValue(item)]));
}
async function runProgram(source,input) {
  for(let attempt=0;;++attempt) {
    try {
      return await native.run(source,input);
    } catch(error) {
      if(attempt===2 || error.code!=='NATIVE_TIMEOUT' || error.details?.execution!=='none' ||
         error.details.phase==='execute') throw error;
      // Retry only an interrupted setup that never reached any SDK call.
    }
  }
}
const api = {
  ...native,
  direct(name,...args) {
    return this.invoke(swapEntrypoints ? 'run' : 'call',name,args);
  },
  single(name,...args) {
    return this.invoke(swapEntrypoints ? 'call' : 'run',name,args);
  },
  async invoke(mode,name,args) {
    let result;
    for(let attempt=0;;++attempt) {
      try {
        result=mode==='run'
          ? await runProgram('return globalThis[input.name](...input.args)',{name,args})
          : await native.run(`return ${name}(...input);`,args);
        break;
      } catch(error) {
        if(attempt===2 || name!=='GetActiveTake' || error.code!=='NATIVE_TIMEOUT') throw error;
      }
    }
    if (name in matrix) {
      completed[mode].add(name);
      if (registryReport) {
        const samples=(registrySamples[name]??={call:[],run:[]})[mode];
        if (samples.length<3) {
          const sample={args:args.map(auditValue),result:auditValue(result)};
          const input=JSON.stringify(sample.args);
          if (!samples.some(previous=>JSON.stringify(previous.args)===input)) samples.push(sample);
        }
      }
    }
    return result;
  },
  async run(source,input=null) {
    const names = new Set(Array.from(source.matchAll(/\b([A-Za-z_]\w*)\s*\(/g), match => match[1])
      .filter(name => Object.hasOwn(matrix, name)));
    if (input?.name && Object.hasOwn(matrix, input.name)) names.add(input.name);
    const traced = `const called=[];
      for(const name of ${JSON.stringify([...names])}) {
        const invoke=globalThis[name];
        globalThis[name]=(...args)=>{
          const result=invoke(...args);called.push(name);return result;
        };
      }
      const result=((input)=>{${source}\n})(input);
      return {result:result===undefined?null:result,called};`;
    const result=await runProgram(traced,input);
    for (const name of result.called) if (name in matrix) completed.run.add(name);
    return result.result;
  }
};
const report = {bench: {}, batchSize};
const assert = (ok, msg) => { if (!ok) throw Error(msg); };
const reject = async (f, code) => {
  try { await f(); } catch (e) { if (e.code === code) return e; throw Error(code + ': ' + e.code + ' ' + e.message); }
  throw Error('Expected ' + code);
};
const diag = async () => (await reaper.debug.getDiagnostics()).nativeBridge;
const diff = (a, b) => Object.fromEntries(Object.keys(a).map(k => [k, b[k] - a[k]]));

async function verifyEffect(name, mode, mutate, readback, detail={}) {
  let timedOut=false;
  try {
    await mutate();
  } catch(error) {
    if(error.code!=='NATIVE_TIMEOUT' || error.details?.execution!=='partial') throw error;
    timedOut=true;
  }
  assert(await readback(),name+' effect readback');
  if(timedOut) {
    report.effectsAfterTimeout ??= [];
    report.effectsAfterTimeout.push({api:name,mode,...detail});
  }
}

function removeSend(type,track,index,count) {
  return verifyEffect('RemoveTrackSend',swapEntrypoints?'run':'call',
    async()=>assert(await api.direct('RemoveTrackSend',track,type,index),'remove temporary send'),
    async()=>await api.invoke('call','GetTrackNumSends',[track,type])===count,{category:type});
}

async function verifyBitmapOperations(invoke) {
  const color=0xffffffff;
  const bitmap=await invoke('LICE_CreateBitmap',0,16,16);
  const source=await invoke('LICE_CreateBitmap',0,16,16);
  await invoke('LICE_Clear',source,color);
  const paint=[
    ['LICE_FillRect',2,3,9,9,color,1,0],
    ['LICE_DrawRect',2,3,9,9,color,1,0],
    ['LICE_BorderedRect',2,3,9,9,color,color,1,0],
    ['LICE_PutPixel',8,8,color,1,0],
    ['LICE_Line',2,3,12,12,color,1,0,false],
    ['LICE_LineInt',2,3,12,12,color,1,0,false],
    ['LICE_ThickFLine',2,3,12,12,color,1,0,2],
    ['LICE_DrawCBezier',2,2,5,5,9,9,12,12,color,1,0,false,1],
    ['LICE_FillCBezier',2,2,5,5,9,9,12,12,14,color,1,0,false,1],
    ['LICE_Arc',8,8,3,0,3,color,1,0,false],
    ['LICE_Circle',8,8,3,color,1,0,false],
    ['LICE_FillCircle',8,8,3,color,1,0,false],
    ['LICE_RoundRect',2,2,10,10,2,color,1,0,false],
    ['LICE_FillTriangle',2,2,13,2,8,13,color,1,0],
    ['LICE_FillTrapezoid',2,12,2,4,10,13,color,1,0],
    ['LICE_FillConvexPolygon',[2,12,12,2],[2,2,12,12],4,color,1,0],
    ['LICE_GradRect',2,2,8,8,1,1,1,1,0,0,0,0,0,0,0,0,0],
    ['LICE_MultiplyAddRect',2,2,8,8,1,1,1,1,255,0,0,255],
    ['LICE_DrawChar',2,2,65,color,1,0],
    ['LICE_DrawText',2,2,'A',color,1,0],
    ['LICE_DrawGlyph',2,2,color,[255,255,255,255],2,2,1,0],
    ['LICE_SimpleFill',0,0,color,0xffffffff,0],
    ['LICE_ClearRect',2,2,8,8,0,color],
    ['LICE_Copy',source],
    ['LICE_Blit',source,2,2,1,1,8,8,1,0],
    ['LICE_Blit',source,2,2,1,1,8,8,1,0xf0],
    ['LICE_Blur',source,2,2,1,1,8,8],
    ['LICE_ScaledBlit',source,2,2,10,10,0,0,8,8,1,0],
    ['LICE_ScaledBlit',source,2,2,10,10,0,0,8,8,1,0x10100],
    ['LICE_RotatedBlit',source,2,2,10,10,0,0,8,8,.1,true,1,0,0,0]
  ];
  for(const [name,...args] of paint) {
    await invoke('LICE_Clear',bitmap,0);
    await invoke(name,bitmap,...args);
    const result=await invoke('LICE__GetBits',bitmap);
    assert(result.pixels.some(pixel=>pixel!==0),name+' left every pixel unchanged');
  }
  assert(await invoke('LICE_CombinePixels',0,color,1,0)===color,'combined pixel');
  const clip=await invoke('LICE_ClipLine',-2,4,20,4,0,0,15,15);
  assert(clip.returnValue && clip.out.pX1Out===0 && clip.out.pX2Out===14,'clipped line '+JSON.stringify(clip));
  const text=await invoke('LICE_MeasureText','AB',null,null);
  assert(text.out.w>0 && text.out.h>0,'glyph measurement');
  assert(await invoke('LICE__resize',bitmap,10,14),'resize bitmap');
  assert(await invoke('LICE__GetWidth',bitmap)===10 && await invoke('LICE__GetHeight',bitmap)===14,'bitmap dimensions');
  assert(await invoke('LICE__GetRowSpan',bitmap)>=10 && await invoke('LICE__IsFlipped',bitmap)===false,'memory bitmap storage');
  await invoke('LICE__Destroy',source);
  await invoke('LICE__Destroy',bitmap);
}

async function verifyProjectModes(invoke,track,envelope) {
  const project=0;
  const key='contract';
  await invoke('GetSetProjectAuthor',project,true,'Bridge acceptance',256);
  const author=await invoke('GetSetProjectAuthor',project,false,null,256);
  assert(author.out.author==='Bridge acceptance','project author');
  await invoke('GetSetProjectNotes',project,true,'Acceptance notes',4096);
  const notes=await invoke('GetSetProjectNotes',project,false,null,4096);
  assert(notes.out.notesNeedBig==='Acceptance notes','project notes');
  await invoke('SetProjectGrid',project,.25);
  const grid=await invoke('GetSetProjectGrid',project,false,0,0,0);
  assert(grid.out.divisionInOutOptional===.25,'grid division');
  await invoke('GetSetProjectGrid',project,true,.125,1,.25);
  const swing=(await invoke('GetSetProjectGrid',project,false,0,0,0)).out;
  assert(swing.divisionInOutOptional===.125 && swing.swingmodeInOutOptional===1 &&
         Math.abs(swing.swingamtInOutOptional-.25)<.0001,'swing grid readback');
  assert(await invoke('SetProjExtState',project,key,'sample','readback')>0,'project extension write');
  const state=await invoke('GetProjExtState',project,key,'sample',null,256);
  assert(state.returnValue && state.out.valOutNeedBig==='readback','project extension read');
  const entry=await invoke('EnumProjExtState',project,key,0,null,256,null,256);
  assert(entry.returnValue && entry.out.keyOutOptional.toLowerCase()==='sample' &&
         entry.out.valOutOptional==='readback','project extension enumeration '+JSON.stringify(entry));
  await invoke('SetProjExtState',project,key,'sample','');
  assert(!(await invoke('GetProjExtState',project,key,'sample',null,256)).returnValue,'project extension deletion');

  const count=await invoke('CountTempoTimeSigMarkers',project);
  assert(await invoke('AddTempoTimeSigMarker',project,4,111,3,4,false),'tempo marker insertion');
  let index=await invoke('FindTempoTimeSigMarker',project,4);
  assert(index>=count,'new tempo marker index');
  assert(await invoke('SetTempoTimeSigMarker',project,index,4,-1,-1,116,3,4,false),'tempo marker update');
  const tempo=await invoke('GetTempoTimeSigMarker',project,index,null,null,null,null,null,null,null);
  assert(tempo.returnValue && tempo.out.bpmOut===116 && tempo.out.timesig_numOut===3,'tempo marker readback');
  const flags=await invoke('GetSetTempoTimeSigMarkerFlag',project,index,0,false);
  await invoke('GetSetTempoTimeSigMarkerFlag',project,index,flags|16,true);
  assert(((await invoke('GetSetTempoTimeSigMarkerFlag',project,index,0,false))&16)!==0,'tempo marker flags');
  await invoke('GetSetTempoTimeSigMarkerBasis',project,index,.5,true);
  assert(await invoke('GetSetTempoTimeSigMarkerBasis',project,index,0,false)===.5,'tempo beat basis');
  assert(await invoke('DeleteTempoTimeSigMarker',project,index),'tempo marker deletion');

  const markerNumber=await invoke('AddProjectMarker',project,false,2,2,'original',81);
  assert(markerNumber===81,'marker number');
  const versions=[
    ['SetProjectMarker',markerNumber,false,3,3,'one'],
    ['SetProjectMarker2',project,markerNumber,false,3,3,'two'],
    ['SetProjectMarker3',project,markerNumber,false,3,3,'three',0],
    ['SetProjectMarker4',project,markerNumber,false,3,3,'four',0,0],
    ['SetProjectMarkerByIndex',project,0,false,3,3,markerNumber,'five',0],
    ['SetProjectMarkerByIndex2',project,0,false,3,3,markerNumber,'six',0,0]
  ];
  for(const [name,...args] of versions) {
    assert(await invoke(name,...args),name);
    const recorded=await invoke('EnumProjectMarkers3',project,0,null,null,null,null,null,null);
    assert(recorded.out.posOut===3 && recorded.out.nameOut===args.find(v=>typeof v==='string'),name+' readback');
  }
  const region=await invoke('AddRegionOrMarker',project,true,5,6,'render range',82,0);
  assert(region && await invoke('GetRegionOrMarkerInfo_Value',project,region,'D_ENDPOS')===6,'region creation');
  const markerChanged=await invoke('SetRegionOrMarkerInfo_Value',project,region,'D_ENDPOS',7);
  assert(markerChanged===1,'change region end '+JSON.stringify(markerChanged));
  assert(await invoke('GetSetRegionOrMarkerInfo',project,region,'D_ENDPOS',null)===7,'region end readback');
  await invoke('GetSetRegionOrMarkerInfo',project,region,'B_UISEL',true);
  assert(await invoke('GetRegionOrMarkerInfo_Value',project,region,'B_UISEL')===1,'typed region selection');
  await invoke('SetRegionRenderMatrix',project,82,track,4);
  const assigned=await invoke('EnumRegionRenderMatrix',project,82,0);
  assert(assigned?.handle===track.handle,'region render assignment');
  await invoke('SetRegionRenderMatrix',project,82,track,-1);
  assert(await invoke('EnumRegionRenderMatrix',project,82,0)===null,'remove render assignment');
  const found=await invoke('GetRegionOrMarker',project,1,null);
  assert(found?.handle===region.handle,'region by index');
  assert(await invoke('DeleteProjectMarkerByIndex',project,1),'delete region by index');
  assert(await invoke('DeleteProjectMarkerByIndex',project,0),'delete marker by index');

  const originalPoints=await invoke('CountEnvelopePoints',envelope);
  assert(await invoke('InsertEnvelopePoint',envelope,30,.25,0,0,false,false),'insert envelope point');
  assert(await invoke('InsertEnvelopePointEx',envelope,-1,31,.5,0,0,false,false),'insert envelope point Ex');
  index=await invoke('GetEnvelopePointByTime',envelope,30);
  assert(await invoke('SetEnvelopePoint',envelope,index,null,.75,null,null,true,false),'update envelope point');
  assert((await invoke('GetEnvelopePoint',envelope,index,null,null,null,null,null)).out.valueOut===.75,'point value readback');
  await invoke('Envelope_SortPoints',envelope);
  index=await invoke('GetEnvelopePointByTimeEx',envelope,-1,31);
  assert(await invoke('SetEnvelopePointEx',envelope,-1,index,null,.25,null,null,null,false),'update point Ex');
  assert((await invoke('GetEnvelopePointEx',envelope,-1,index,null,null,null,null,null)).out.valueOut===.25,'point Ex value readback');
  await invoke('Envelope_SortPointsEx',envelope,-1);
  assert(await invoke('DeleteEnvelopePointEx',envelope,-1,index),'delete exact envelope point');
  assert(await invoke('DeleteEnvelopePointRange',envelope,29,31),'delete envelope range');
  assert(await invoke('InsertEnvelopePointEx',envelope,-1,31,.5,0,0,false,false),'insert point into deletion range');
  assert(await invoke('DeleteEnvelopePointRangeEx',envelope,-1,29,32),'delete envelope range Ex');
  assert(await invoke('CountEnvelopePoints',envelope)===originalPoints,'restore envelope point count');
}

async function verifyMouseModifiers(invoke) {
  const context='MM_CTX_ITEM_CLK';
  const read=async flag=>(await invoke('GetMouseModifier',context,flag,null,128)).out.actionOut;
  const before=await read(0);
  await invoke('SetMouseModifier',context,0,'40001 c');
  const assigned=await read(0);
  assert(assigned.startsWith('40001'),'assigned mouse action '+assigned);
  await invoke('SetMouseModifier',context,1024,'3');
  assert(await read(1024)==='3','mouse action selection and move flags');
  await invoke('SetMouseModifier',context,0,'-1');
  assert(await read(0)===before,'restored mouse modifier');
  await invoke('SetMouseModifier',context,-1,'-1');
  assert(await read(0)===before,'restored mouse context');
}

async function verifyFXRouting(invoke,mode) {
  const track=await invoke('GetTrack',0,0);
  const destination=await invoke('GetTrack',0,2);
  const name='NativeAcceptance/tone.jsfx';
  assert(await invoke('TrackFX_GetByName',track,name,false)===0,'existing JSFX lookup');
  const item=await api.invoke('call','CreateNewMIDIItemInProj',[destination,2,4,null]);
  const first=await invoke('GetActiveTake',item);
  const second=await invoke('AddTakeToMediaItem',item);
  assert((await invoke('GetTake',item,0)).handle===first.handle &&
         (await invoke('GetMediaItemTake',item,1)).handle===second.handle,'take retrieval by index');
  const guid=(await invoke('GetSetMediaItemTakeInfo_String',second,'GUID',null,false)).out.stringNeedBig;
  assert((await invoke('GetMediaItemTakeByGUID',0,guid)).handle===second.handle,'take retrieval by GUID');
  assert((await invoke('GetMediaItemTake_Item',second)).handle===item.handle &&
         (await invoke('GetMediaItemTake_Track',second)).handle===destination.handle,'take parent objects');
  await invoke('SetActiveTake',second);
  assert((await invoke('GetActiveTake',item)).handle===second.handle,'activate second take');
  await invoke('SelectAllMediaItems',0,false);
  await invoke('SetMediaItemSelected',item,true);
  assert((await invoke('GetSelectedMediaItem',0,0)).handle===item.handle,'selected media item');

  const trackCount=owner=>api.invoke('call','TrackFX_GetCount',[owner]);
  const takeCount=owner=>api.invoke('call','TakeFX_GetCount',[owner]);
  const update=(name,args,readback)=>verifyEffect(name,mode,()=>invoke(name,...args),readback);
  await update('TrackFX_CopyToTrack',[track,0,destination,0,false],
    async()=>await trackCount(destination)===1 && await trackCount(track)===1);
  await update('TrackFX_CopyToTake',[destination,0,first,0,true],
    async()=>await takeCount(first)===1 && await trackCount(destination)===0);
  await update('TakeFX_CopyToTake',[first,0,second,0,false],
    async()=>await takeCount(first)===1 && await takeCount(second)===1);
  await update('TakeFX_CopyToTrack',[first,0,destination,0,true],
    async()=>await takeCount(first)===0 && await trackCount(destination)===1);

  for(const [prefix,owner] of [['TrackFX',destination],['TakeFX',second]]) {
    await update(prefix+'_SetEnabled',[owner,0,false],async()=>!await api.invoke('call',prefix+'_GetEnabled',[owner,0]));
    await update(prefix+'_SetEnabled',[owner,0,true],()=>api.invoke('call',prefix+'_GetEnabled',[owner,0]));
    await update(prefix+'_SetOffline',[owner,0,true],()=>api.invoke('call',prefix+'_GetOffline',[owner,0]));
    await update(prefix+'_SetOffline',[owner,0,false],async()=>!await api.invoke('call',prefix+'_GetOffline',[owner,0]));
    await update(prefix+'_SetParamNormalized',[owner,0,0,.75],
      async()=>Math.abs(await api.invoke('call',prefix+'_GetParamNormalized',[owner,0,0])-.75)<1e-6);
    await update(prefix+'_SetNamedConfigParm',[owner,0,'renamed_name','Copied JSFX'],async()=>{
      const config=await api.invoke('call',prefix+'_GetNamedConfigParm',[owner,0,'renamed_name',null,128]);
      return config.returnValue && config.out.bufOutNeedBig==='Copied JSFX';
    });
    await update(prefix+'_SetPinMappings',[owner,0,0,0,2,0],async()=>{
      const pin=await api.invoke('call',prefix+'_GetPinMappings',[owner,0,0,0,null]);
      return pin.returnValue===2 && pin.out.high32Out===0;
    });
  }
  const env=await invoke('TakeFX_GetEnvelope',second,0,0,true);
  assert(env,'create take FX envelope');
  assert(await invoke('TakeFX_Delete',second,0) && await invoke('TakeFX_GetCount',second)===0,'delete take FX');
  assert(await invoke('TrackFX_Delete',destination,0) && await invoke('TrackFX_GetCount',destination)===0,'delete copied track FX');
  assert(await invoke('DeleteTrackMediaItem',destination,item),'remove FX fixture item');
}

async function verifyMediaObjects(invoke,mode,track) {
  await invoke('SetOnlyTrackSelected',track);
  await invoke('SetTrackSelected',track,false);
  assert(await invoke('GetSelectedTrack',0,0)===null,'clear track selection');
  await invoke('SetTrackSelected',track,true);
  assert((await invoke('GetSelectedTrack',0,0)).handle===track.handle,'restore track selection');
  const index=await invoke('CountMediaItems',0);
  const item=await invoke('AddMediaItemToTrack',track);
  assert(item && (await invoke('GetMediaItem',0,index))?.handle===item.handle,'added media item');
  const take=await invoke('AddTakeToMediaItem',item);
  const owned=await invoke('PCM_Source_CreateFromType','MIDI');
  assert(await invoke('SetMediaItemTake_Source',take,owned),'transfer MIDI source');
  const source=await invoke('GetMediaItemTake_Source',take);
  assert((await invoke('GetMediaSourceType',source,null,128)).out.typebufOut==='MIDI','attached MIDI source');
  await reject(()=>invoke('PCM_Source_Destroy',owned),'INVALID_HANDLE');
  assert(await invoke('DeleteTrackMediaItem',track,item),'delete media item');
  const midi=await api.invoke('call','CreateNewMIDIItemInProj',[track,1,2,null]);
  const editable=await invoke('GetActiveTake',midi);
  assert(await invoke('MIDI_InsertEvt',editable,true,false,0,[176,7,0],3),'insert MIDI bytes');
  const message=await invoke('MIDI_GetEvt',editable,0,null,null,null,null,64);
  assert(JSON.stringify(message.out.msgOut)==='[176,7,0]','MIDI bytes readback');
  assert(await invoke('DeleteTrackMediaItem',track,midi),'delete MIDI fixture');
  assert(await invoke('CountMediaItems',0)===index,'removed media item');

  const accessor=await invoke('CreateTrackAudioAccessor',track);
  assert(accessor,'create track audio accessor');
  await invoke('DestroyAudioAccessor',accessor);
  await reject(()=>invoke('GetAudioAccessorStartTime',accessor),'INVALID_HANDLE');
  const marker=await invoke('AddProjectMarker2',0,false,1,1,'Disposable marker',72,0);
  assert(marker===72 && await invoke('DeleteProjectMarker',0,marker,false),'delete temporary marker');
  assert(!(await invoke('EnumProjectMarkers3',0,0,null,null,null,null,null,null)).returnValue,'removed marker');

  const count=await invoke('TrackFX_GetCount',track);
  let indexFX;
  await verifyEffect('TrackFX_AddByName',mode,
    async()=>{indexFX=await invoke('TrackFX_AddByName',track,'NativeAcceptance/tone.jsfx',false,-1);},
    async()=>await api.invoke('call','TrackFX_GetCount',[track])===count+1);
  if(indexFX===undefined) indexFX=count;
  const oracle=(name,...args)=>api.invoke('call',name,args);
  await verifyEffect('TrackFX_SetParam',mode,
    ()=>invoke('TrackFX_SetParam',track,indexFX,0,.75),
    async()=>Math.abs((await oracle('TrackFX_GetParam',track,indexFX,0,null,null)).returnValue-.75)<1e-6);
  await verifyEffect('TrackFX_SetNamedConfigParm',mode,
    ()=>invoke('TrackFX_SetNamedConfigParm',track,indexFX,'renamed_name','Temporary JSFX'),
    async()=> (await oracle('TrackFX_GetNamedConfigParm',track,indexFX,'renamed_name',null,256)).out.bufOutNeedBig==='Temporary JSFX');
  await verifyEffect('TrackFX_Delete',mode,
    ()=>invoke('TrackFX_Delete',track,indexFX),
    async()=>await oracle('TrackFX_GetCount',track)===count);
  const envelope=await invoke('GetFXEnvelope',track,0,0,true);
  const initialPoints=await invoke('CountAutomationItems',envelope);
  await verifyEffect('InsertAutomationItem',mode,
    ()=>invoke('InsertAutomationItem',envelope,-1,4+initialPoints,1),
    async()=>await oracle('CountAutomationItems',envelope)===initialPoints+1);
  const oldVolume=await oracle('GetMediaTrackInfo_Value',track,'D_VOL');
  const volume=oldVolume===.75 ? .5 : .75;
  const undoLabel='Track-only change '+mode;
  assert(await oracle('SetMediaTrackInfo_Value',track,'D_VOL',volume),'edit track volume for Undo notice');
  await verifyEffect('Undo_OnStateChangeEx2',mode,
    ()=>invoke('Undo_OnStateChangeEx2',0,undoLabel,1,0),
    async()=>await oracle('Undo_CanUndo2',0)===undoLabel);
}

async function switchProject(track,project) {
  await reaper.fs.writeText('switch-tab','1');
  for(let i=0;i<200 && !(await reaper.fs.stat('switched')).exists;i++) await new Promise(r=>setTimeout(r,25));
  await reject(()=>api.direct('GetMediaTrackInfo_Value',track,'D_VOL'),'INVALID_HANDLE');
  await reject(()=>api.direct('CountTracks',project),'INVALID_HANDLE');
  assert(await api.direct('CountTracks',0)===0,'new project');
  const previous=(await api.direct('EnumProjects',0,null,0)).returnValue;
  assert(await api.run("return CountTracks(input)",previous)===3,'read inactive project');
  report.projectChanged=true;
}

async function verifyFixture() {
  await reaper.lifecycle.ready;
  assert(await api.has('CountTracks'), 'grant');
  assert(await api.has('Main_OnCommand'), 'host action grant');
  await api.direct('Main_OnCommand',40296,0);
  assert(await api.direct('CountSelectedTracks',0)===3,'select all via native command');
  await api.single('Main_OnCommandEx',40297,0,0);
  assert(await api.direct('CountSelectedTracks',0)===0,'unselect via native command');
  if (dialogTitle) {
    const choice = await api.direct('ShowMessageBox', 'Native message', dialogTitle+'-message', 0);
    const inputs = await api.run("return GetUserInputs(input,1,'Name','bridge',256)",dialogTitle+'-inputs');
    const cancelled = await api.direct('GetUserInputs',dialogTitle+'-cancel',1,'Name','bridge',256);
    assert(choice===1 && inputs.returnValue && inputs.out.retvals_csv==='bridge' && !cancelled.returnValue,'native dialogs');
    report.dialogs={choice,text:inputs.out.retvals_csv,cancelled:!cancelled.returnValue};
  }
  await api.invoke('call','OnStopButton',[]);
  await api.direct('Undo_BeginBlock2',0);
  await api.single('PreventUIRefresh',1);
  await api.single('PreventUIRefresh',-1);
  await api.direct('Undo_EndBlock','Native acceptance',-1);
  await reject(()=>api.direct('PreventUIRefresh',-1),'INVALID_ARGUMENT');
  assert(JSON.stringify((await api.single('__mergesort',[9,1,0,3],2,2,'asc',null)).out.base)==='[0,3,9,1]','native record comparator');
  await reject(()=>api.direct('ExecProcess',null,100),'INVALID_ARGUMENT');
  await reject(()=>api.run("return AddRemoveReaScript(true,0,null,true)"),'INVALID_ARGUMENT');
  await api.direct('SetRenderLastError','Native acceptance');
  await api.single('SetRenderLastError','');
  await api.single('ReaScriptError','');
  const obsolete=await api.direct('get_midi_config_var','midi',null);
  assert(obsolete.returnValue===null && obsolete.out.szOut===0,'deprecated MIDI configuration');
  const keys=await api.single('kbd_formatKeyName',{fVirt:1,key:65},null);
  assert(typeof keys.out.s==='string' && keys.out.s.length>0,'native key formatting');
  const imagePeaks={channels:1,rate:1000,points:8,max:Array(8).fill(0.75),min:Array(8).fill(-0.5)};
  const peakBitmap=await api.direct('GetPeaksBitmap',imagePeaks,1,8,16,null);
  assert(peakBitmap && await api.direct('LICE__GetWidth',peakBitmap)===8,'new peak bitmap');
  const reused=await api.run("return GetPeaksBitmap(input.data,1,8,16,input.bmp)",{data:imagePeaks,bmp:peakBitmap});
  assert(reused.handle===peakBitmap.handle,'reuse peak bitmap');
  await api.release(peakBitmap);
  const menuSource=await api.direct('GetContextMenu',1);
  if(menuSource){
    const copy=await api.direct('DuplicateCustomizableMenu',menuSource,null);
    assert(copy.returnValue && copy.out.destmenu,'owned menu copy');
    await api.single('kbd_reprocessMenu',copy.out.destmenu,await api.single('SectionFromUniqueID',0));
    await api.release(copy.out.destmenu);
  }
  const storage = await api.direct('realloc_cmd_register_buf',[97,0],8);
  assert(await api.single('realloc_cmd_ptr',storage,8,128),'resize owned buffer');
  const versionText = await api.direct('GetProjectName',0,storage,128);
  assert(typeof versionText.out.bufOut==='string' && (await api.read(storage)).length===128,'registered output buffer');
  await api.direct('realloc_cmd_clear',storage);
  await reject(()=>api.read(storage),'INVALID_HANDLE');
  const icons = await api.direct('GetIconThemeStruct',null);
  assert(icons.out.szOut>0 && 'toolbar_save' in icons.returnValue,'typed icon theme');
  const scaled=await api.single('GetIconThemePointerForDPI',null,256);
  assert('toolbar_save' in scaled,'scaled icon theme');
  assert(await api.direct('GetIconThemePointer','reaweb_missing_test_icon')===null,'unknown icon');
  const colorTheme = await api.direct('GetColorThemeStruct',null);
  assert(colorTheme.out.szOut>0 && Object.keys(colorTheme.returnValue).length>0,'typed color theme snapshot');
  const shortcut = await api.single('kbd_getCommandName',40001,null,await api.single('SectionFromUniqueID',0));
  assert(typeof shortcut.out.s==='string','bounded shortcut name');
  const font = await api.direct('LICE_CreateFont');
  assert(font,'font creation');
  await api.single('LICE__SetFromHFont',font,{family:'Arial',height:14},0);
  await api.direct('LICE__DestroyFont',font);
  const project = (await api.direct('EnumProjects', -1, null, 256)).returnValue;
  assert(await api.direct('CountTracks',project) === 3, 'project handle');
  const firstTab=(await api.run("return EnumProjects(0,null,0)")).returnValue;
  assert(firstTab && await api.direct('CountTracks',firstTab)===3,'enumerate project by index');
  assert((await api.direct('EnumProjects',99,null,0)).returnValue===null,'end of project enumeration');
  const targets=await api.direct('ResolveRenderPattern',0,null,'$project',null,0);
  const resolved=await api.run("return ResolveRenderPattern(0,null,'$project',null,input)",Math.max(4096,targets.returnValue));
  assert(Array.isArray(resolved.out.targets) && resolved.returnValue===targets.returnValue,'render pattern sizing and filenames');
  await api.direct('SetCursorContext',2,null);
  const arrange = await api.direct('GetSet_ArrangeView2',0,false,0,0,0,0);
  assert(arrange.out.end_timeInOut > arrange.out.start_timeInOut,'arrange outputs');
  if (await api.has('GetPlayLoopCnt')) {
    const wide = await api.direct('GetPlayLoopCnt',0,null);
    assert(typeof wide.returnValue.int64 === 'string' && typeof wide.out.render_skip_loopcnt.int64 === 'string','int64 output');
  }
  const track = await api.direct('GetTrack', 0, 0);
  const hostVersion = await api.direct('GetAppVersion');
  report.host = hostVersion;
  report.sdk = {available: 0, unavailable: [], excluded: 0};
  let descriptions = [];
  let registryPart = 0;
  const saveDescriptions = async () => {
    await reaper.fs.writeText(`sdk-registry-${++registryPart}.json`, JSON.stringify(Object.fromEntries(descriptions)));
    descriptions = [];
  };
  for (const [name, exclusion] of Object.entries(matrix)) {
    const d = await api.describe(name);
    assert(d.available === d.runAvailable, 'API parity ' + name);
    if (exclusion) {
      assert(d.reason === 'UNSUPPORTED_API' && d.exclusionCode === exclusion && d.exclusionDetail, name);
      report.sdk.excluded++;
    } else if (!d.available) {
      assert(d.reason === 'HOST_UNAVAILABLE', name + ': ' + d.reason);
      report.sdk.unavailable.push(name);
    } else report.sdk.available++;
    if (registryReport) {
      descriptions.push([name,d]);
      if (descriptions.length===50) await saveDescriptions();
    }
  }
  if (descriptions.length) await saveDescriptions();
  if(fxContract || mediaContract || projectContract) {
    report.verifiedScenarios={call:[],run:[]};
    report.readbacks=[];
    await api.direct('OnStopButton');
    for(const mode of ['call','run']) {
      const invoke=(name,...args)=>api.invoke(mode,name,args);
      if(fxContract) {
        await verifyFXRouting(invoke,mode);
        report.verifiedScenarios[mode].push('trackAndTakeFXRouting');
      } else if (mediaContract) {
        await verifyMediaObjects(invoke,mode,track);
        report.verifiedScenarios[mode].push('mediaObjectsSourcesAndAccessors');
      } else {
        const envelope=await api.direct('GetFXEnvelope',track,0,0,true);
        await verifyBitmapOperations(invoke);
        report.verifiedScenarios[mode].push('bitmapPixelsAndBlitFlags');
        await verifyProjectModes(invoke,track,envelope);
        report.verifiedScenarios[mode].push('projectMetadataGridMarkersRenderMatrixAndEnvelopes');
      }
    }
    await switchProject(track,project);
    return;
  }
  const envelope=await api.direct('GetFXEnvelope',track,0,0,true);
  const exercisedEntry=swapEntrypoints ? 'run' : 'call';
  const exercise=(name,...args)=>api.invoke(exercisedEntry,name,args);
  report.verifiedScenarios={[exercisedEntry]:[]};
  await verifyBitmapOperations(exercise);
  report.verifiedScenarios[exercisedEntry].push('bitmapPixelsAndBlitFlags');
  await verifyProjectModes(exercise,track,envelope);
  report.verifiedScenarios[exercisedEntry].push('projectMetadataGridMarkersRenderMatrixAndEnvelopes');
  await verifyMouseModifiers(exercise);
  report.verifiedScenarios[exercisedEntry].push('mouseModifierFlagsAndReset');
  await reject(() => api.direct('GetTrack', 0, 2147483648), 'INVALID_ARGUMENT');
  await reject(() => api.direct('GetMediaTrackInfo_Value', {handle:'fake'}, 'D_VOL'), 'INVALID_HANDLE');
  await reject(() => api.direct('GetMediaTrackInfo_Value', track, 'P_EXT:unsafe'), 'INVALID_ARGUMENT');
  await reject(() => api.run("TrackFX_AddByName(null,'ReaEQ',false,-1)"), 'INVALID_HANDLE');
  const nameKey='P_NAME';
  const originalName=(await api.direct('GetSetMediaTrackInfo_String',track,nameKey,null,false)).out.stringNeedBig;
  assert(await api.run("return GetSetMediaTrackInfo_String(input,'P_NAME','Native Bridge track',true)",track),'set track name');
  assert(await api.direct('GetSetMediaTrackInfo',track,nameKey,null)==='Native Bridge track','typed string property read');
  assert(await api.direct('GetSetMediaTrackInfo_String',track,nameKey,originalName,true),'restore track name');
  const oldMute=await api.direct('GetSetMediaTrackInfo',track,'B_MUTE',null);
  await api.run("return GetSetMediaTrackInfo(input,'B_MUTE',true)",track);
  assert(await api.direct('GetSetMediaTrackInfo',track,'B_MUTE',null)===true,'typed boolean property write');
  await api.direct('GetSetMediaTrackInfo',track,'B_MUTE',oldMute);
  const oldHardware=await api.direct('GetTrackNumSends',track,1);
  const hardware=await api.run("return CreateTrackSend(input,null)",track);
  if (hardware>=0) {
    assert(await api.direct('GetTrackNumSends',track,1)===oldHardware+1,'hardware send created');
    await removeSend(1,track,hardware,oldHardware);
  }
  await api.direct('SetExtState','bridge','case','roundtrip',false);
  assert(await api.single('GetExtState','bridge','case')==='roundtrip','scoped state');
  await api.single('DeleteExtState','bridge','case',false);
  const mainWindow = await api.direct('GetMainHwnd');
  const dock = await api.single('DockIsChildOfDock',mainWindow,null);
  assert(typeof dock.out.isFloatingDockerOut==='boolean', 'validated window role');
  await reject(()=>api.direct('MIDIEditor_GetMode',mainWindow),'INVALID_HANDLE');
  assert((await api.direct('GetTrackInfo',0,null)).out.flags === (await api.run('return GetTrackInfo(input,null)',track)).out.flags, 'track index or handle');
  await reject(()=>api.direct('TrackFX_AddByName',track,'../outside',false,-1),'INVALID_ARGUMENT');
  assert(await api.direct('ValidatePtr2',0,track,'MediaTrack*'), 'validated typed pointer');
  assert(await api.direct('ValidatePtr',track,'PCM_source*')===false, 'mismatched pointer type returns false');
  assert(await api.run("return GetSetMediaTrackInfo(input,'D_VOL',null)", track) === await api.direct('GetMediaTrackInfo_Value',track,'D_VOL'),'typed property');
  const theme = await api.direct('GetColorTheme',0,0);
  assert(Number.isInteger(theme),'legacy theme color');
  if (!String(await api.direct('GetOS')).startsWith('Win'))
    await reject(()=>api.direct('GetColorTheme',-1,0),'API_UNAVAILABLE');
  const filters = await api.single('plugin_getFilterList');
  assert(filters.length>=2 && filters.some(x=>x.includes('*')), 'filter list');
  assert(await api.direct('file_exists','index.html'), 'entry-relative file');
  await reject(()=>api.direct('file_exists','../outside'),'INVALID_ARGUMENT');
  const chunk = await api.single('GetTrackStateChunk',track,null,65536,false);
  assert(chunk.returnValue && chunk.out.strNeedBig.includes('<TRACK'), 'bounded state chunk');
  const old = await api.direct('GetSetTrackState',track,null,65536);
  assert(old.returnValue && old.out.str.includes('<TRACK'), 'legacy state query');
  const ownedChunk = await api.direct('GetSetObjectState',track,'');
  assert(ownedChunk.includes('<TRACK'),'heap chunk copy');
  const allocation=await api.direct('GetSetObjectState',track,{owned:true});
  assert(allocation.text.includes('<TRACK'),'owned heap text');
  await api.single('FreeHeapPtr',allocation.allocation);
  await reject(()=>api.direct('FreeHeapPtr',allocation.allocation),'INVALID_HANDLE');
  assert(await api.direct('plugin_getapi','CountTracks')==='CountTracks','SDK function reference');
  assert((await api.direct('get_config_var','__numcpu',null)).returnValue>0,'typed CPU count');
  assert(await api.direct('RecursiveCreateDirectory','media-output',0)>0,'entry-relative directory');
  await api.invoke('call','OnPlayButton',[]);
  const hook=await api.direct('Audio_RegHardwareHook',true,'stats');
  assert(hook.returnValue>0 && (await api.read(hook.out.reg)).blocks>=0,'native audio callback');
  assert((await api.direct('Audio_RegHardwareHook',false,hook.out.reg)).returnValue>0,'unregister native audio hook');
  const osc=await api.single('CreateLocalOscHandler',null,'queue');
  assert(Array.isArray((await api.read(osc)).packets),'native OSC queue');
  await reject(()=>api.direct('SendLocalOscMessage',osc,[0,0,0,0],4),'INVALID_ARGUMENT');
  await api.direct('DestroyLocalOscHandler',osc);
  const screenset=await api.direct('screenset_registerNew','bridge-ui','state',[11,7]);
  assert(JSON.stringify(await api.read(screenset.out.param))==='[11,7]','screenset bytes');
  await api.single('screenset_unregisterByParam',screenset.out.param);
  const oldScreens=await api.single('screenset_register','legacy-ui','state',[3]);
  assert((await api.read(oldScreens.out.param))[0]===3,'legacy screenset');
  await api.direct('screenset_unregister','legacy-ui');
  assert(await api.direct('LICE_LoadPNGFromResource',null,65534,null)===null,'missing module PNG');
  const surface=await api.direct('LICE_CreateBitmap',1,8,8);
  const dc=await api.direct('LICE__GetDC',surface);
  if (dc) {
    await api.single('LICE_Clear',dc,4294967295);
    assert(await api.direct('LICE_GetPixel',surface,0,0)===4294967295,'borrowed device context draw');
  }
  await api.direct('LICE__Destroy',surface);
  if (dc) { await reject(()=>api.direct('LICE__GetWidth',dc),'INVALID_HANDLE');await api.release(dc); }
  const midiSink=await api.direct('PCM_Sink_CreateMIDIFile','media-output/export.mid',null,0,120,960);
  assert(midiSink,'create MIDI file sink');
  await api.release(midiSink);
  if(swapEntrypoints) assert((await api.invoke('call','PCM_Sink_Enum',[0,null])).returnValue,'first installed codec');
  const codecs=await api.run("let a=[];for(let i=0;i<64;i++){let e=PCM_Sink_Enum(i,null);if(!e.returnValue)break;a.push(e.returnValue);}return a");
  const wave=codecs.find(c=>c===0x77617665);
  assert(wave,'host WAVE sink');
  const tag=[wave&255,(wave>>>8)&255,(wave>>>16)&255,wave>>>24];
  assert((await api.direct('PCM_Sink_GetExtension',tag,4)).toLowerCase().includes('wav'),'encoder extension');
  const config=await api.direct('PCM_Sink_ShowConfig',tag,4,'self');
  if(config){assert((await api.read(config)).length>=4,'encoder window bytes');await api.release(config);}
  const sink=await api.direct('PCM_Sink_Create','media-output/export.wav',tag,4,1,48000,false);
  assert(sink,'create WAVE file sink');
  await api.run("return method(input,'WriteDoubles',[[0.25,0.5,0,-0.25]],4,1,0,1)",sink);
  assert(await api.direct('method',sink,'GetNumChannels')===1,'sink channel count');
  await api.release(sink);
  const eventsHandle=await api.direct('MIDI_eventlist_Create');
  const sysex={frameOffset:7,bytes:[240,125,65,66,67,68,247]};
  await api.run("return method(input.handle,'AddItem',input.event)",{handle:eventsHandle,event:sysex});
  const event=await api.direct('method',eventsHandle,'EnumItems',0);
  assert(event.event.frameOffset===7 && JSON.stringify(event.event.bytes)===JSON.stringify(sysex.bytes),'variable-length MIDI record');
  await api.direct('method',eventsHandle,'DeleteItem',0);
  assert(await api.run("return method(input,'GetSize')",eventsHandle)===0,'MIDI record deletion');
  await api.release(eventsHandle);
  const resampler=await api.direct('Resampler_Create');
  await api.direct('method',resampler,'SetRates',44100,44100);
  const frames=await api.run("return method(input,'ResamplePrepare',64,1)",resampler);
  const processed=await api.direct('method',resampler,'ResampleOut',Array(frames).fill(0.25),64);
  assert(processed.length>0 && processed.every(Number.isFinite),'resampled PCM block');
  await api.release(resampler);
  const pitch=await api.run("return ReaperGetPitchShiftAPI(20)");
  await api.direct('method',pitch,'set_srate',44100);
  await api.run("method(input,'set_nch',1);method(input,'set_tempo',1);method(input,'set_shift',1.25);method(input,'Reset');return null",pitch);
  const tone=Array.from({length:1024},(_,i)=>0.25*Math.sin(2*Math.PI*i/64));
  let shifted=[];
  for (let i=0;i<48 && !shifted.some(x=>Math.abs(x)>0.0001);++i) {
    shifted=await api.run("method(input.dsp,'BufferDone',input.audio);return method(input.dsp,'GetSamples',1024)",{dsp:pitch,audio:tone});
  }
  await api.direct('method',pitch,'FlushSamples');
  assert(shifted.length>0 && shifted.every(Number.isFinite) && shifted.some(x=>Math.abs(x)>0.0001),'pitch-shifted PCM block');
  await api.release(pitch);
  const block = {channels:1,rate:48000,samples:Array(32).fill(0.5)};
  const peaks = await api.direct('CalculatePeaks',block,{channels:1,rate:12000,points:8});
  const floats = await api.single('CalculatePeaksFloatSrcPtr',block,{channels:1,rate:12000,points:8});
  assert(peaks.out.pksBlock.max.length>0 && JSON.stringify(peaks.out.pksBlock.max)===JSON.stringify(floats.out.pksBlock.max),'peak transfer');
  const probe = await Promise.all([
    api.single('GetCurrentProjectInLoadSave'),
    api.single('GetItemEditingTime2',null,null).then(result=>result.out.flagsOut),
    api.single('TrackFX_GetFloatingWindow',track,0),
    api.single('plugin_getImportableProjectFilterList')
  ]);
  assert(Number.isInteger(probe[1]) && Array.isArray(probe[3]),'host role and file filters');
  const menu = await api.direct('GetContextMenu',0);
  if (menu) await api.run('kbd_reprocessMenu(input,SectionFromUniqueID(0));return null',menu);
  await api.direct('DockWindowRefreshForHWND',mainWindow);
  const png = await api.direct('LICE_LoadPNG','pixel.png',null);
  const reusedBitmap=await api.run("return LICE_LoadPNG('pixel.png',input)",png);
  assert(reusedBitmap?.handle===png.handle,'reused PNG destination');
  const pixel = await api.run('return LICE__GetBits(input)',png);
  assert(pixel.width===1 && pixel.height===1 && pixel.pixels.length===1,'PNG snapshot');
  await api.direct('LICE__Destroy',png);
  assert(await api.direct('ReaperGetPitchShiftAPI',20),'owned pitch interface');
  assert(typeof await api.direct('EnumerateFiles','.',0)==='string','app directory listing');
  await api.direct('EnumerateSubdirectories','.',0);
  for (const n of ['resolve_fn','resolve_fn2','image_resolve_fn','relative_fn']) {
    const a=['tone.wav',null,4096];
    if(n==='resolve_fn2') a.push(null);
    let resolvedFile;
    for(let attempt=0;;++attempt) {
      try {
        resolvedFile=await api.direct(n,...a);
        break;
      } catch(error) {
        if(attempt===2 || error.code!=='NATIVE_TIMEOUT') throw error;
      }
    }
    assert(resolvedFile.out.out.includes('tone.wav'),'resolved file '+n);
  }
  for (const n of ['GetPeakFileName','GetPeakFileNameEx','GetPeakFileNameEx2']) {
    const a=['tone.wav',null,4096];
    if(n!=='GetPeakFileName') a.push(false);
    if(n==='GetPeakFileNameEx2') a.push('.reapeaks');
    assert((await api.direct(n,...a)).out[ n==='GetPeakFileName' ? 'bufOut' : 'buf' ].length>0,n);
  }
  const sendsBefore=await api.direct('GetTrackNumSends',track,0);
  const send=await api.run('return CreateTrackSend(input,GetTrack(0,1))',track);
  assert(send>=0 && typeof await api.direct('GetSetTrackSendInfo',track,0,send,'D_VOL',null)==='number','typed send property');
  assert(await api.direct('GetSetTrackSendInfo_String',track,0,send,'P_EXT:test','value',true),'scoped send string');
  await removeSend(0,track,send,sendsBefore);
  for (const n of ['GetEnvelopeStateChunk','GetSetEnvelopeState','GetSetEnvelopeState2']) {
    const a=[envelope,null,65536];
    if(n!=='GetSetEnvelopeState') a.push(false);
    const r=await api.direct(n,...a);
    assert(r.returnValue && Object.values(r.out)[0].includes('<'),n);
  }
  const baselineAutomationItems=await api.invoke('call','CountAutomationItems',[envelope]);
  let ai;
  await verifyEffect('InsertAutomationItem',swapEntrypoints?'run':'call',
    async()=>{ ai=await api.direct('InsertAutomationItem',envelope,-1,0,1); },
    async()=>await api.invoke('call','CountAutomationItems',[envelope])===baselineAutomationItems+1);
  if(ai===undefined) ai=baselineAutomationItems;
  assert(ai>=0 && await api.direct('GetSetAutomationItemInfo_String',envelope,ai,'P_POOL_NAME','review',true),'set pool name');
  assert(await api.direct('GetSetProjectInfo_String',0,'PROJECT_TITLE','Native SDK test',true),'set project title');
  await api.direct('GetSetTrackMIDISupportFile',0,track,0,null);
  assert((await api.direct('GetSetTrackState2',track,null,65536,false)).returnValue,'legacy track chunk');
  assert((await api.direct('GetSetObjectState2',track,'',false)).includes('<TRACK'),'owned object-state buffer');
  const wav = await api.direct('PCM_Source_CreateFromFile','tone.wav');
  const pcm=await api.direct('PCM_Source_CreateFromSimple',{channels:1,rate:48000,samples:[0,0.25,0.5,0]},null);
  assert(await api.direct('GetMediaSourceSampleRate',pcm)===48000,'memory PCM decoder');
  await api.release(pcm);
  const preview=await api.direct('PlayPreview',{source:wav,loop:true,volume:0});
  assert(preview.returnValue && (await api.read(preview.out.preview)).position>=0,'owned preview');
  assert(await api.direct('StopPreview',preview.out.preview),'stop owned preview');
  const routed=await api.direct('PlayTrackPreview2',0,{source:wav,track,loop:true,volume:0});
  assert(routed.returnValue,'track preview');
  assert(await api.direct('StopTrackPreview2',0,routed.out.preview),'stop track preview');
  const firstPeak=await api.direct('PCM_Source_BuildPeaks',wav,0);
  if(firstPeak) await api.direct('PCM_Source_BuildPeaks',wav,2);
  assert(await api.direct('GetSubProjectFromSource',wav)===null,'non-project source');
  assert(wav && await api.run('return GetMediaSourceSampleRate(input)',wav)===48000,'owned WAV snapshot');
  const backing=(await api.direct('GetMediaSourceFileName',wav,null,4096)).out.filenamebufOut;
  await reaper.fs.writeText('snapshot-check.json',JSON.stringify(backing));
  for (let i=0;i<200 && !(await reaper.fs.stat('snapshot-checked')).exists;i++)
    await new Promise(resolve=>setTimeout(resolve,25));
  assert((await reaper.fs.stat('snapshot-checked')).exists,'snapshot isolation');
  const secondWav=await api.single('PCM_Source_CreateFromFileEx','tone.wav',true);
  await api.direct('PCM_Source_Destroy',secondWav);
  const hires=await api.direct('HiresPeaksFromSource',wav,{channels:1,rate:1000,points:4});
  assert(hires.out.block.max.length<=4,'high-resolution peaks');
  const bounded = await api.direct('CalculateNormalization',wav,2,-6,0,0);
  assert(Number.isFinite(bounded) && bounded>0, 'bounded normalization');
  await api.run('PCM_Source_Destroy(input);return null',wav);
  await reject(()=>api.direct('PCM_Source_CreateFromFile','index.html'),'INVALID_ARGUMENT');
  await reject(()=>api.direct('StuffMIDIMessage',1,144,60,0),'INVALID_ARGUMENT');
  assert(await api.direct('Resampler_Create'), 'owned SDK DSP object');
  const color = await api.direct('ColorToNative', 3, 7, 129);
  const rgb = await api.single('ColorFromNative',color,null,null,null);
  assert(rgb.out.rOut===3 && rgb.out.gOut===7 && rgb.out.bOut===129, 'integer outputs');
  const guid = await api.single('GetTrackGUID',track);
  assert(typeof guid==='string' && guid.length===38, 'GUID return');
  const bitmap = await api.direct('LICE_CreateBitmap', 0, 16, 16);
  assert(await api.run('LICE_Clear(input,4294967295); return LICE_GetPixel(input,2,2)', bitmap)===4294967295, 'bitmap');
  const snapshot = await api.direct('LICE__GetBits',bitmap);
  assert(snapshot.width===16 && snapshot.pixels.length===256 && snapshot.pixels[0]===4294967295,'owned bitmap snapshot');
  await api.run('LICE__Destroy(input);return null', bitmap);
  await reject(()=>api.direct('LICE__GetWidth',bitmap),'INVALID_HANDLE');
  const midi = await api.direct('CreateNewMIDIItemInProj', track, 5, 6, null);
  const take = await api.direct('GetActiveTake',midi);
  await api.direct('MIDI_DisableSort',take);
  await api.single('MIDI_Sort',take);
  for (const n of ['GetItemStateChunk','GetSetItemState','GetSetItemState2']) {
    const a=[midi,null,65536];
    if(n!=='GetSetItemState') a.push(false);
    assert((await api.direct(n,...a)).returnValue,n);
  }
  assert(typeof await api.direct('GetSetMediaItemInfo',midi,'D_POSITION',null)==='number','typed item property');
  assert(typeof await api.direct('GetSetMediaItemTakeInfo',take,'D_VOL',null)==='number','typed take property');
  await api.direct('TakeFX_GetFloatingWindow',take,0);
  await reject(()=>api.direct('TrackFX_SetPreset',track,0,'../bad'),'INVALID_ARGUMENT');
  await reject(()=>api.direct('TakeFX_SetPreset',take,0,'../bad'),'INVALID_ARGUMENT');
  if (await api.has('GetTakeMarkerInfo') && await api.has('SetTakeMarkerInfo')) {
    const marker = await api.direct('SetTakeMarker',take,-1,'SDK marker',0.125,null);
    assert(marker>=0, 'insert take marker');
    assert(await api.direct('SetTakeMarkerInfo',take,marker,'LENGTH',0.25), 'write marker length');
    const first = await api.run("return GetTakeMarkerInfo(input.take,input.marker,'LENGTH')",{take,marker});
    assert(await api.run("return SetTakeMarkerInfo(input.take,input.marker,'LENGTH',0.5)",{take,marker}), 'run write marker length');
    const second = await api.direct('GetTakeMarkerInfo',take,marker,'LENGTH');
    assert(first===0.25 && second===0.5, 'marker readback ' + JSON.stringify([first,second]));
    report.takeMarker = {host:hostVersion,first,second};
    assert(await api.direct('DeleteTakeMarker',take,marker),'remove take marker');
  }
  const takeFx=await api.direct('TakeFX_AddByName',take,'NativeAcceptance/tone.jsfx',-1);
  assert(takeFx>=0,'test take FX');
  const markerId=await api.direct('AddProjectMarker2',0,false,2,2,'SDK marker',-1,0);
  const otherTrack=await api.direct('GetTrack',0,1);
  const sendIndex=await api.direct('CreateTrackSend',track,otherTrack);
  assert(markerId>=0 && sendIndex>=0,'marker and send fixtures');
  await verifyEffect('Undo_OnStateChangeEx2',swapEntrypoints?'run':'call',
    ()=>api.direct('Undo_OnStateChangeEx2',0,'SDK acceptance state',-1,-1),
    async()=>await api.invoke('call','Undo_CanUndo2',[0])==='SDK acceptance state');
  const source=await api.direct('GetMediaItemTake_Source',take);
  const inputs={track,item:midi,take,source,envelope,project:0,zero:0,off:false,time:1,empty:null,
    capacity:4096,underlying:-1,identifier:':bypass',text:'',numberText:'1',functionName:'CountTracks',
    extension:'wav',colorName:'col_main_bg2',command:40296};
  report.readbacks=[];
  report.deviceReadbacks={};
  report.discrepancies={};
  const undoIndex=await api.direct('Undo_GetCurEntry',0);
  for (const [name,parameters] of Object.entries(readbacks)) {
    const property=name==='GetEnvelopeInfo_Value' ? 'I_TCPH' : name.endsWith('Info_Value') ? 'D_VOL' : 'fx_name';
    const args=parameters.map(key=>key==='property' ? property : inputs[key]);
    if(name.startsWith('GetTrackReceive')) args[0]=otherTrack;
    if(name.startsWith('Undo_GetEntry') || name==='Undo_IsEntryAltTree') {
      if(undoIndex<0) continue;
      args[1]=undoIndex;
    }
    if(name==='Undo_GetEntryTime') {
      await reaper.fs.writeText('undo-index',String(undoIndex));
      for(let i=0;i<200 && !(await reaper.fs.stat('undo-time')).exists;i++) await new Promise(resolve=>setTimeout(resolve,25));
      const lua=await reaper.fs.readText('undo-time');
      const values={lua};
      for(const mode of ['call','run']) {
        try { values[mode]=mode==='call' ? await api.invoke('call',name,args) : await api.run('return Undo_GetEntryTime(0,input)',undoIndex); }
        catch(error) { values[mode]={code:error.code,message:error.message}; }
      }
      report.undoTimestamp=values;
      if(values.call!==values.run || Number(lua)!==values.call || !(values.call>0)) report.discrepancies[name]=values;
      assert(!report.discrepancies[name],'SDK undo timestamp '+JSON.stringify(values));
      report.readbacks.push(name);
      continue;
    }
    const direct=await api.invoke('call',name,args);
    const evaluated=await api.run('return globalThis[input.name](...input.args)',{name,args});
    if(name==='GetInputOutputLatency' || name==='GetOutputLatency') {
      for(const reading of [direct,evaluated]) {
        const values=typeof reading==='number' ? [reading] : Object.values(reading.out);
        assert(values.every(Number.isFinite),'device latency '+name);
      }
      report.deviceReadbacks[name]=[direct,evaluated];
      continue;
    }
    assert(JSON.stringify(direct)===JSON.stringify(evaluated),'call/run result differs for '+name);
    report.readbacks.push(name);
  }
  assert((await api.direct('GetMediaSourceType',source,null,128)).out.typebufOut==='MIDI','borrowed source');
  await reject(()=>api.direct('PCM_Source_Destroy',source),'INVALID_HANDLE');
  await reject(()=>api.direct('SetMediaItemTake_Source',take,source),'INVALID_HANDLE');
  assert(await api.direct('RemoveTrackSend',track,0,sendIndex),'delete send fixture');
  assert(await api.direct('DeleteProjectMarker',0,markerId,false),'delete marker fixture');
  const detached = await api.direct('PCM_Source_CreateFromType','MIDI');
  await reject(()=>api.direct('SetMediaItemTake_Source',take,detached),'INVALID_ARGUMENT');
  const emptyItem = await api.direct('AddMediaItemToTrack',track);
  const emptyTake = await api.direct('AddTakeToMediaItem',emptyItem);
  const previousSource = await api.direct('GetMediaItemTake_Source',emptyTake);
  if (previousSource) assert((await api.direct('GetMediaSourceType',previousSource,null,128)).out.typebufOut==='EMPTY','host placeholder');
  assert(await api.single('SetMediaItemTake_Source',emptyTake,detached),'source transfer');
  await reject(()=>api.direct('PCM_Source_Destroy',detached),'INVALID_HANDLE');
  if (previousSource) await reject(()=>api.direct('GetMediaSourceType',previousSource,null,128),'INVALID_HANDLE');
  const attached = await api.direct('GetMediaItemTake_Source',emptyTake);
  assert((await api.direct('GetMediaSourceType',attached,null,128)).out.typebufOut==='MIDI','transferred MIDI source');
  assert(await api.direct('DeleteTrackMediaItem',track,emptyItem),'release transferred source');
  assert(await api.direct('MIDI_InsertEvt',take,true,false,0,[176,7,0],3),'MIDI insert');
  const evt = await api.run('return MIDI_GetEvt(input,0,null,null,null,null,64)',take);
  assert(JSON.stringify(evt.out.msgOut)==='[176,7,0]', 'MIDI bytes '+JSON.stringify(evt));
  await reject(()=>api.direct('MIDI_InsertEvt',take,false,false,0,[144],3),'INVALID_ARGUMENT');
  await reject(()=>api.direct('MIDI_SetAllEvts',take,[1,2,3],3),'INVALID_ARGUMENT');
  const accessor = await api.direct('CreateTrackAudioAccessor',track);
  await reject(()=>api.direct('GetAudioAccessorSamples',accessor,44100,64,0,8192,null),'INVALID_ARGUMENT');
  await api.single('DestroyAudioAccessor',accessor);
  await reject(()=>api.direct('GetAudioAccessorStartTime',accessor),'INVALID_HANDLE');
  assert(await api.direct('DeleteTrackMediaItem',track,midi),'remove MIDI fixture');
  const name = await api.direct('TrackFX_GetFXName', track, 0, null, 512);
  assert(name.out.bufOut.includes('Tone'), JSON.stringify(name));
  const foreign = JSON.parse(await reaper.fs.readText('../Effects/NativeAcceptance/foreign.json'));
  await reject(()=>api.direct('GetMediaTrackInfo_Value',foreign,'D_VOL'),'INVALID_HANDLE');
  const extra = await api.direct('TrackFX_AddByName',track,'NativeAcceptance/tone.jsfx',false,-1);
  assert(extra > 0,'add FX');
  assert(await api.direct('TrackFX_SetParam',track,extra,0,1), 'set FX parameter');
  const readback = await api.direct('TrackFX_GetParam',track,extra,0,null,null);
  assert(readback.returnValue===1,'FX readback ' + JSON.stringify(readback));
  assert(await api.direct('TrackFX_Delete',track,extra) && await api.direct('TrackFX_GetCount',track)===1,'delete FX');
  const p = await api.direct('TrackFX_GetParam', track, 0, 0, null, null);
  assert(p.out.minvalOut === 0 && p.out.maxvalOut === 1, 'FX parameter bounds');
  assert(await api.direct('TrackFX_SetNamedConfigParm',track,0,'renamed_name','Native QA'), 'rename FX');
  assert((await api.direct('TrackFX_GetNamedConfigParm',track,0,'renamed_name',null,128)).out.bufOutNeedBig === 'Native QA', 'FX name');
  if(swapEntrypoints) {
    await api.invoke('call','SetTrackSelected',[track,true]);
    assert((await api.invoke('call','GetSelectedTrack',[0,0]))?.handle===track.handle,'selected track readback');
  }
  const loop = 'const count_tracks=CountSelectedTracks(0); const tracks=[]; for(let i=0;i<count_tracks;i++){ const t=GetSelectedTrack(0,i);const v=GetMediaTrackInfo_Value(t,"D_VOL"); if(v<input.threshold)continue;const fx=[];const n=TrackFX_GetCount(t);for(let j=0;j<n;j++)fx.push(TrackFX_GetEnabled(t,j)); tracks.push({volume:v,fx});}return {count_tracks,tracks}';
  const oracle = JSON.parse(await reaper.fs.readText('oracle.json'));
  for (const n of [0,1,3]) {
    await api.run('for(let i=0;i<3;i++)SetTrackSelected(GetTrack(0,i),i<input);return null', n);
    const before = await diag();
    const result = await api.run(loop,{threshold:0.5});
    const counts = diff(before,await diag());
    assert(counts.requests===1 && counts.responses===1, 'run message count');
    assert(JSON.stringify(result) === JSON.stringify(oracle[n]), JSON.stringify(result));
  }
  assert(await api.run('for(let i=0;i<CountTracks(0);i++)if(TrackFX_GetCount(GetTrack(0,i)))return i;return -1')===0,'early return');
  const item = await api.direct('GetMediaItem',0,0);
  await reaper.fs.writeText('delete-item','1');
  for(let i=0;i<200 && !(await reaper.fs.stat('deleted')).exists;i++) await new Promise(r=>setTimeout(r,25));
  await reject(()=>api.direct('GetMediaItemInfo_Value',item,'D_VOL'),'INVALID_HANDLE');
  const err = await reject(()=>api.run('SetMediaTrackInfo_Value(input,"D_VOL",0.75);throw Error("partial")',track),'NATIVE_JS_ERROR');
  assert(err.details.execution==='partial' && await api.direct('GetMediaTrackInfo_Value',track,'D_VOL')===0.75,'partial write');
  await reject(()=>api.run('for(;;){}'),'NATIVE_TIMEOUT');
  await reject(()=>api.run('return "x".repeat(300000)'),'NATIVE_DATA_LIMIT');
  await reject(()=>api.run('return (async()=>1)()'),'NATIVE_DATA');
  await reject(()=>api.run('const x={};x.self=x;return x'),'NATIVE_DATA');
  await api.run('globalThis.previous=1;return null');
  assert(await api.run('return typeof previous')==='undefined','isolation');
  report.lua = JSON.parse(await reaper.fs.readText('lua.json'));
  await api.direct('OnStopButton');
  assert((await api.single('GetPlayState')&1)===0,'stopped playback before control-surface edits');
  for(const mode of ['call','run']) {
    const invoke=(name,...args)=>api.invoke(mode,name,args);
    const index=await invoke('CountTracks',0);
    await invoke('InsertTrackInProject',0,index,0);
    const tr=await invoke('GetTrack',0,index);
    assert(tr && await invoke('CountTracks',0)===index+1,'insert track '+mode);
    await invoke('SetOnlyTrackSelected',tr);
    assert(await invoke('IsTrackSelected',tr),'selected track '+mode);
    for(const [verb,key,on,off] of [['Mute','B_MUTE',1,0],['Solo','I_SOLO',1,0],['Pan','D_PAN',0.25,0],['Volume','D_VOL',0.5,1]]) {
      const continuous=verb==='Pan' || verb==='Volume';
      const command='CSurf_On'+verb+'Change';
      await verifyEffect(command,mode,()=>invoke(command,tr,on,...(continuous?[false]:[])),async()=>{
        const observed=await api.invoke('call','GetMediaTrackInfo_Value',[tr,key]);
        return verb==='Solo' ? observed>0 : Math.abs(observed-on)<0.00001;
      });
      await verifyEffect(command+'Ex',mode,()=>invoke(command+'Ex',tr,off,...(continuous?[false]:[]),false),
        async()=>Math.abs(await api.invoke('call','GetMediaTrackInfo_Value',[tr,key])-off)<0.00001);
    }
    const clip=await invoke('CreateNewMIDIItemInProj',tr,1,3,null);
    const tk=await invoke('GetActiveTake',clip);
    assert(await invoke('SetMediaItemPosition',clip,2,false) && await invoke('SetMediaItemLength',clip,3,false),'set item extent');
    assert(await invoke('GetMediaItemInfo_Value',clip,'D_POSITION')===2 && await invoke('GetMediaItemInfo_Value',clip,'D_LENGTH')===3,'item extent readback');
    await invoke('SetMediaItemSelected',clip,true);
    assert(await invoke('IsMediaItemSelected',clip),'item selection');
    assert(await invoke('MIDI_InsertNote',tk,true,false,0,96,0,60,90,null),'insert note');
    assert(await invoke('MIDI_SetNote',tk,0,null,null,null,null,null,62,100,false),'edit note');
    const note=await invoke('MIDI_GetNote',tk,0,null,null,null,null,null,null,null);
    assert(note.out.pitchOut===62 && note.out.velOut===100,'edited note');
    assert(await invoke('MIDI_InsertCC',tk,true,false,24,176,0,7,64),'insert CC');
    assert(await invoke('MIDI_SetCC',tk,0,null,null,null,null,null,null,80,false),'edit CC');
    assert((await invoke('MIDI_GetCC',tk,0,null,null,null,null,null,null,null)).out.msg3Out===80,'edited CC');
    assert(await invoke('MIDI_SetCCShape',tk,0,1,0,false),'set CC shape');
    assert((await invoke('MIDI_GetCCShape',tk,0,null,null)).out.shapeOut===1,'CC shape');
    assert(await invoke('MIDI_InsertTextSysexEvt',tk,true,false,12,1,[65,66],2),'insert text event');
    const textIndex=await invoke('MIDI_EnumSelTextSysexEvts',tk,-1);
    assert(textIndex>=0 && await invoke('MIDI_SetTextSysexEvt',tk,textIndex,null,null,null,1,[67,68],2,false),'edit text event');
    const textEvent=await invoke('MIDI_GetTextSysexEvt',tk,textIndex,null,null,null,null,null,64);
    assert(JSON.stringify(textEvent.out.msgOptional)==='[67,68]','text bytes '+JSON.stringify(textEvent));
    await invoke('MIDI_SelectAll',tk,true);
    for(const [family,enumerator] of [['Note','Notes'],['CC','CC'],['TextSysexEvt','TextSysexEvts']]) {
      assert(await invoke('MIDI_EnumSel'+enumerator,tk,-1)===0,'selected '+family);
      assert(await invoke('MIDI_Delete'+family,tk,0),'delete '+family);
    }
    const remaining=await invoke('MIDI_CountEvts',tk,null,null,null);
    assert(Object.values(remaining.out).every(n=>n===0),'empty MIDI take');
    await invoke('DeleteTrack',tr);
    assert(await invoke('CountTracks',0)===index,'delete track '+mode);
  }
  for (const n of [10,100,1000]) {
    report.bench[n] = {};
    for (const mode of ['call','run']) {
      const samples = [];
      for (let rep=0;rep<repeats;rep++) {
        const before=await diag(), start=performance.now();
        if (mode==='call') {
          for(let i=0;i<n/2;i++) {
            await native.run('return SetMediaTrackInfo_Value(input, "D_VOL", 0.75);', track);
            assert(await native.run('return GetMediaTrackInfo_Value(input, "D_VOL");', track)===0.75,'readback');
          }
        } else {
          for(let done=0;done<n;done+=batchSize) {
            assert(await native.run('for(let i=0;i<input.pairs;i++){SetMediaTrackInfo_Value(input.track,"D_VOL",0.75);if(GetMediaTrackInfo_Value(input.track,"D_VOL")!==0.75)return false;}return true',
              {track,pairs:Math.min(n-done,batchSize)/2}), 'run readback');
          }
        }
        const elapsed=performance.now()-start, counters=diff(before,await diag());
        assert(counters.calls===n && counters.requests===counters.responses,'benchmark counts');
        samples.push({elapsed,...counters});
      }
      report.bench[n][mode]=samples;
    }
  }
  await switchProject(track,project);
}
try { await verifyFixture(); }
catch(e) { report.error=[e.code,e.details?.api,e.message].filter(Boolean).join(' '); report.stack=e.stack; }
report.completedCalls=Object.fromEntries(Object.entries(completed).map(([mode,names])=>[mode,[...names].sort()]));
if (registryReport && !report.error) {
  const samples=Object.entries(registrySamples);
  for (let i=0;i<samples.length;i+=30)
    await reaper.fs.writeText(`sdk-samples-${i}.json`,JSON.stringify(Object.fromEntries(samples.slice(i,i+30))));
}
await reaper.fs.writeText('report.json',JSON.stringify(report));
