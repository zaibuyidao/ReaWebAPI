export async function windowsAuditCases({track, target, item, take},
  {probe, native, check, near, same, until, blocked, audioTake, reference, directory, messageCases, inputDialogTitle,
   menuPrefixes, midiLoopback, processEdges, resourceMethod}) {
  const handle = object => object?.handle;
  const name = 'Windows SDK acceptance';
  const bitmapDigest=pixels=>pixels.reduce((hash,pixel)=>Math.imul(hash^pixel,16777619)>>>0,2166136261);

  const omit={omit:true};
  await probe('windows-audit-polygon-wide-clipped-edge',['LICE_FillConvexPolygon'],
    'Matches the native raster for a large triangle whose actual edge slopes survive scaling and clipping.',async sdk=>{
      const expected=Number(await reference('probe-audit-drawing-scale polygon-wide-clipped-edge'));
      const bitmap=await native('LICE_CreateBitmap',1,12,8);
      const base=0xff102030;
      try {
        same(await native('method',bitmap,'SetDrawingScale',384),384,'physical scale');
        await native('LICE_Clear',bitmap,base);
        await sdk('LICE_FillConvexPolygon',bitmap,[1,12,6000000],[-2,10,1000000],3,0xffdc9118,1,0);
        const pixels=await native('method',bitmap,'ReadPixels',0,0,18,12);
        const painted=pixels.filter(pixel=>pixel!==base).length;
        check(painted>0 && painted<pixels.length,'large triangle draws a clipped shape');
        same(bitmapDigest(pixels),expected,'each band matches the C++ raster');
        const unsafe=await sdk('LICE_FillConvexPolygon',bitmap,[1,12,6000000],[-20000,10,20],3,0xffdc9118,1,0)
          .then(()=>null,error=>error);
        check(unsafe?.code==='INVALID_ARGUMENT','an overflowing clipped edge is rejected');
        same(bitmapDigest(await native('method',bitmap,'ReadPixels',0,0,18,12)),expected,'rejection leaves the bitmap intact');
        return {painted,digest:expected,guarded:true};
      } finally { await native('LICE__Destroy',bitmap); }
    });

  await probe('windows-audit-sink-lossy-delayed-write',['PCM_Sink_CreateEx'],
    'Separates encoder latency from the JavaScript budget and records exactly one native write.',async(_sdk,mode,record)=>{
      const result=JSON.parse(await reference('probe-audit-slow-lossy-write '+mode));
      check(result.error==='' && result.elapsed>=60,'finished the native encode after the script deadline interval');
      same(result.text,'2 1 0.125 -0.250\n','wrote the requested frames once');
      record('PCM_Sink_CreateEx',[],{comparison:'delayed host write'});
      return result;
    });

  await probe('windows-audit-scaled-blit-large-step',['LICE_ScaledBlit'],
    'Compares near-limit source steps in both directions and verifies that overflowing cursors leave the target intact.',async(sdk,_mode,record)=>{
      const comparisons=JSON.parse(await reference('probe-audit-blit-large-step'));
      const source=await native('LICE_CreateBitmap',0,32772,2), dst=await native('LICE_CreateBitmap',0,4,4);
      const base=0xff061234, results=[];
      try {
        await native('LICE_Clear',source,0xff304500);
        for (const first of [0,32758]) {
          const pixels=Array.from({length:24},(_,i)=>0xff304500+(first+i%12)%127+128*Math.floor(i/12));
          await native('method',source,'WritePixels',first,0,12,2,pixels);
        }
        for (const [name,x,width,sx,sw,gain,flags,expected] of comparisons) {
          await native('LICE_Clear',dst,base);
          const error=await sdk('LICE_ScaledBlit',dst,source,x,1,width,1,sx,0,sw,1,gain,flags)
            .then(()=>'',problem=>problem.code);
          const pixels=await native('method',dst,'ReadPixels',0,0,4,4);
          results.push({name,error,equal:pixels.every((pixel,i)=>pixel===expected[i]),
            native:expected.filter(pixel=>pixel!==base).length,bridge:pixels.filter(pixel=>pixel!==base).length});
        }
      } finally {
        await native('LICE__Destroy',dst);
        await native('LICE__Destroy',source);
      }
      const [copies,guards,last]=[results.slice(0,7),results.slice(7,10),results[10]];
      check(copies.length===7 && copies.every(row=>row.equal && row.native===(row.name==='reverse'?0:1) && !row.error),
        'large single-pixel source advances match all native pixels: '+JSON.stringify(results));
      check(guards.every(row=>row.equal && row.bridge===0 && row.error==='INVALID_ARGUMENT'),'overflow guards preserve the destination');
      check(last.name==='channel-gain' && last.native===2 && last.bridge===0 && last.error==='INVALID_ARGUMENT',
        'an extended channel copy gain still has a bridge-only restriction: '+JSON.stringify(last));
      record('LICE_ScaledBlit',[],{comparison:'C++ SDK',copies:copies.length,guards:guards.length,remainingDifference:last.name});
      return {results};
    });

  await probe('windows-audit-flipped-scaled-mixed-bilinear',['LICE_ScaledBlit'],
    'Compares integer channel copies from a 2x flipped source to a 1.5x destination under bilinear filtering.',async(_sdk,mode,record)=>{
      const results=JSON.parse(await reference('probe-audit-flipped-scaled-bridge '+mode+' mixed'));
      const expected=[36,36,25,0];
      same(results.map(item=>item.changed),expected,'aligned, near-integer and clipped physical extents');
      check(results.every(item=>item.equal),'every destination pixel matches the native SDK');
      same(results.map(item=>item.error),['','','','INVALID_ARGUMENT'],'off-grid origin cannot use the SDK channel copy');
      record('LICE_ScaledBlit',[],{comparison:'C++ SDK',variants:results.length});
      return {results};
    });

  for(const source of [false,true]) await probe(
    source?'windows-audit-flipped-scaled-source-bridge':'windows-audit-flipped-scaled-channels-bridge',['LICE_ScaledBlit'],
    'Compares full bitmaps through the bridge and C++ SDK using a test-owned scaled and flipped source.',async(_sdk,mode,record)=>{
      const results=JSON.parse(await reference('probe-audit-flipped-scaled-bridge '+mode+(source?' source':'')));
      const expected=source?[23,24,12,12,0,0]:[36,24,18,24,18,18,36,0,0];
      same(results.map(item=>item.changed),expected,'full and clipped bitmap coverage');
      check(results.every(item=>item.equal),'every destination pixel matches the SDK or stays intact after rejection');
      same(results.map(item=>item.error),expected.map(n=>n?'':'INVALID_ARGUMENT'),'guard both ends of flipped row storage');
      record('LICE_ScaledBlit',[],{comparison:'C++ SDK',variants:results.length});
      return {results};
    });

  await probe('windows-audit-flipped-scaled-channels-native',['LICE_ScaledBlit'],
    'Measures the native integer path row origin with an asymmetric flipped bitmap.',async(_sdk,_mode,record)=>{
      const [systemFlipped,full,clipped]=JSON.parse(await reference('probe-audit-flipped-scaled-channels'));
      check(full.length===2&&clipped.length===2&&full[0]!==full[1]&&clipped[1]===full[1],
        'C++ resolves distinct top and bottom physical rows across destination clipping');
      record('LICE_ScaledBlit',[],{cppOnly:true});
      return {systemFlipped:Boolean(systemFlipped),full,clipped};
    });

  await probe('windows-audit-evidence-pitch-products-pair',['ReaperGetPitchShiftAPI'],
    'Compares the SDK product selector using paired native storage on this host.',async(sdk,mode)=>{
      const rows=JSON.parse(await reference('probe-audit-pitch-products-pair'));
      if(!rows.some(([,status,intact,minimum,maximum])=>status>0 && intact && minimum<maximum))
        blocked('The installed pitch shifters did not report a positive product interval.');
      const pitch=await sdk('ReaperGetPitchShiftAPI',20);
      const method=(...args)=>resourceMethod(mode,pitch,...args);
      const checked=[];
      try {
        for(const [quality,status,intact,minimum,maximum] of rows) {
          check(intact,'native product outputs leave adjacent storage intact');
          if(status>0 && (minimum===null || maximum===null)) continue;
          await method('SetQualityParameter',quality);
          await method('set_srate',48000);
          await method('set_nch',1);
          await method('set_tempo',.8);
          await method('set_shift',1.1);
          const outputs=async(...args)=>{
            const {returnValue,out}=await method('Extended',1,...args);
            return [returnValue,out.minimum,out.maximum];
          };
          same(await outputs(),[status,minimum,maximum],'matching native products');
          same(await outputs(null,omit),[status,minimum,null],'matching minimum only');
          same(await outputs(omit,null),[status,null,maximum],'matching maximum only');
          checked.push({quality,status,minimum,maximum});
        }
        return {checked};
      } finally { await reaper.native.release(pitch); }
    });

  await probe('windows-audit-evidence-pitch-products',['ReaperGetPitchShiftAPI'],
    'Compares managed product bounds, omitted outputs and SDK statuses with native pitch shifters.',async(sdk,mode)=>{
      const readings=JSON.parse(await reference('probe-pitch-products'));
      const storage=JSON.parse(await reference('probe-pitch-products-storage'));
      check(readings.length>1 && readings[0][0]===-1,'C++ SDK returned the default and installed pitch modes');
      const pitch=await sdk('ReaperGetPitchShiftAPI',20);
      check(pitch,'pitch-shifter handle');
      const method=(...args)=>resourceMethod(mode,pitch,...args);
      const outputs=async(...args)=>{
        const {returnValue,out}=await method('Extended',1,...args);
        return [returnValue,out.minimum,out.maximum];
      };
      const number=(hex,last=false)=>{
        const word=last?hex.slice(-16):hex.slice(0,16);
        return new DataView(Uint8Array.from(word.match(/../g),byte=>parseInt(byte,16)).buffer).getFloat64(0,true);
      };
      const verified=[];
      try {
        for(const [quality,mask,status,low,high] of storage) {
          if(mask!==3) continue;
          const referenceRow=readings.find(row=>row[0]===quality);
          check(referenceRow && referenceRow[2]===status,'native status for the selected mode');
          await method('SetQualityParameter',quality);
          await method('set_srate',48000);
          await method('set_nch',1);
          await method('set_tempo',.8);
          await method('set_shift',1.1);
          const minimum=status?number(low,true):null,maximum=status?number(high,true):null;
          same(await outputs(),[status,minimum,maximum],'default product outputs');
          same(await outputs(null,omit),[status,minimum,null],'minimum only');
          same(await outputs(omit,null),[status,null,maximum],'maximum only');
          same(await outputs(omit,omit),[referenceRow[2],null,null],'native status without outputs');
          verified.push({quality,status,minimum,maximum});
        }
        const error=await method('Extended',1,null,null,{}).then(()=>null,e=>e);
        same(error?.code,'INVALID_ARGUMENT','reject the untyped third argument');
        check(verified.some(item=>item.status===1&&item.minimum<item.maximum) && verified.some(item=>item.status===0),
          'the native fixture includes supported and unsupported modes');
        return {verified,selector:1,thirdArgument:error.code};
      } finally { await reaper.native.release(pitch); }
    });
  await probe('windows-audit-evidence-pitch-products-storage',['ReaperGetPitchShiftAPI'],
    'Observes writes to guarded native storage for the products selector.',async(_sdk,_mode,record)=>{
      const readings=JSON.parse(await reference('probe-pitch-products-storage'));
      check(readings.length===30 && readings.every(row=>row.length===6 && row.slice(3).every(hex=>/^[0-9a-f]{128}$/.test(hex))),
        'C++ SDK reported guarded storage for each argument combination');
      record('ReaperGetPitchShiftAPI',[20],{cppExtended:1,combinations:readings.length});
      return {readings};
    });

  await probe('windows-audit-evidence-joystick-enum-omit',['joystick_enum'],
    'Compares SDK enumeration with and without the optional controller name.',async sdk=>{
      const expected=JSON.parse(await reference('state joystick-modes enum'));
      const found=await sdk('joystick_enum',0,omit);
      same(found.returnValue,expected.omitted||null,'SDK GUID with null name pointer');
      same(found.out.namestrOutOptional,null,'omitted name');
      same(expected.id,expected.omitted,'native GUID independent of the name output');
      if(!expected.id) return {connected:false,omitted:true};
      return {connected:true,omitted:true};
    });

  for(const [mode,api] of [['axes','joystick_getaxis'],['info','joystick_getinfo']]) {
    await probe('windows-audit-evidence-joystick-'+mode,[api],
      'Compares the remaining input-device parameters with a native SDK snapshot.',async sdk=>{
        const expected=JSON.parse(await reference('state joystick-modes '+mode));
        if(!expected.id || !expected.counts) blocked('No controller opened and updated through the C++ SDK.');
        const guid=(await native('stringToGuid',expected.id,null)).out.g;
        const device=await native('joystick_create',guid);
        check(device,'create the same controller');
        try {
          check(await native('joystick_update',device),'update device before reading state');
          const [buttons,axes,povs]=expected.counts;
          if(mode==='info') {
            const requests=[[null,omit],[omit,null],[omit,omit]];
            const values=[];
            for(const args of requests) {
              const result=await sdk(api,device,...args);
              values.push([result.returnValue,result.out.axesOutOptional,result.out.povsOutOptional]);
            }
            same(values,expected.variants,'SDK with each or both count outputs omitted');
            return {connected:true,buttons,axes,povs,variants:values};
          }
          if(!expected.ends) blocked('Online controller has no axes.');
          let before=expected, after, samples, matched=false;
          for(let attempt=0;attempt<4&&!matched;++attempt) {
            check(await native('joystick_update',device),'refresh the attached controller');
            samples=[await sdk(api,device,0),await sdk(api,device,axes-1)];
            after=JSON.parse(await reference('state joystick-modes axes'));
            same(after.id,expected.id,'compare the same physical device');
            same(after.counts,expected.counts,'device layout stayed the same');
            check(after.ends?.length===2,'two C++ endpoint samples');
            check(samples.every(value=>value>=-1&&value<=1),'axis values within SDK range');
            matched=samples.every((value,i)=>Math.abs(before.ends[i]-after.ends[i])<.03 &&
              Math.abs(value-before.ends[i])<.03 && Math.abs(value-after.ends[i])<.03);
            if(!matched && attempt<3) before=after;
          }
          check(matched,`axis snapshots differ (bridge ${samples}, C++ before ${before.ends}, after ${after.ends})`);
          for(const index of [-1,axes]) {
            const code=await sdk(api,device,index).then(()=>null,error=>error.code);
            same(code,'INVALID_ARGUMENT','bridge rejects outside the actual axis count');
          }
          return {connected:true,axes,ends:samples,referenceBefore:before.ends,referenceAfter:after.ends};
        } finally { await native('joystick_destroy',device); }
      });
  }

  for(const [kind,api] of [['polygon','LICE_FillConvexPolygon'],['line','LICE_ThickFLine'],['blit','LICE_ScaledBlit'],
    ['background','WDL_VirtualWnd_ScaledBlitBG']]) {
    await probe('windows-audit-aligned-drawing-'+kind+(kind==='line'?'-transparent':''),[api],
      'Compares zero opacity, wide axis-aligned clipping, channel copy or a wide background viewport.',async sdk=>{
        const expected=Number(await reference('probe-audit-aligned-drawing '+kind));
        check(expected>0,'C++ pixel digest');
        const src=await native('LICE_CreateBitmap',0,4,4), dst=await native('LICE_CreateBitmap',0,12,8);
        try {
          await native('LICE_Clear',src,0xff42301c);
          await native('LICE_Clear',dst,0xff705038);
          if(kind==='polygon') await sdk(api,dst,[-40000000,40000000,0],[-20000000,0,4],3,0xff42301c,.001,1);
          else if(kind==='line') await sdk(api,dst,'-2e19',3,'2e19',3,0xff42301c,0,1,1);
          else if(kind==='blit') {
            await sdk(api,dst,src,2,1,4,4,0,0,4,4,1,0xf1);
            same(await sdk(api,dst,src,2,1,5,4,0,0,4,4,1,0xf1).then(()=>null,e=>e.code),
              'INVALID_ARGUMENT','channel transfers require the unscaled SDK branch');
          } else await sdk(api,dst,src,-20000000,1,20000004,4,0,1,5,4,1,0);
          const pixels=await native('method',dst,'ReadPixels',0,0,12,8);
          const digest=bitmapDigest(pixels);
          same(digest,expected,'same SDK pixel data');
          const changed=pixels.filter(pixel=>pixel!==0xff705038).length;
          check(kind==='polygon'||kind==='line' ? changed===0 : changed>0,'expected pixel activity');
          return {digest,changed};
        } finally { await native('LICE__Destroy',src); await native('LICE__Destroy',dst); }
      });
  }





  for(const [kind,api] of [['polygon','LICE_FillConvexPolygon'],['line','LICE_ThickFLine'],
    ['blit','LICE_ScaledBlit'],['background','WDL_VirtualWnd_ScaledBlitBG']]) {
    await probe('windows-audit-extended-gain-'+kind,[api],
      'Compares additive blending below -1 and above 2 with native SDK pixels.',async sdk=>{
        const values=(await reference('probe-audit-extended-gain '+kind)).trim().split(/\s+/).map(Number);
        same(values.length,4,'C++ pixel data for both gains');
        const src=await native('LICE_CreateBitmap',0,4,4),dst=await native('LICE_CreateBitmap',0,12,8);
        const draw=async (gain,mode)=>{
          if(kind==='polygon') return sdk(api,dst,[1,9,6],[1,1,6],3,0xff42301c,gain,mode);
          if(kind==='line') return sdk(api,dst,2,3,9,3,0xff42301c,gain,mode,3);
          if(kind==='blit') return sdk(api,dst,src,1,1,10,6,.25,.25,3.5,3.5,gain,mode);
          return sdk(api,dst,src,1,1,10,6,0,0,12,8,gain,mode);
        };
        try {
          await native('LICE_Clear',src,0xff42301c);
          const observed=[];
          for(const gain of [-2.5,3.25]) {
            await native('LICE_Clear',dst,0xff705038);
            await draw(gain,1);
            const pixels=await native('method',dst,'ReadPixels',0,0,12,8);
            check(pixels.some(c=>c!==0xff705038),'pixels are actually changed');
            observed.push(bitmapDigest(pixels),pixels[3*12+5]);
          }
          same(observed,values,'C++ drawing pixels at both extended gains');
          same(await draw(3.25,0).then(()=>null,error=>error.code),'INVALID_ARGUMENT','other blend modes keep their existing alpha bounds');
          return {gains:[-2.5,3.25],observed};
        } finally {await native('LICE__Destroy',src);await native('LICE__Destroy',dst);}
      });
  }

  await probe('windows-audit-published-surface-registration',['plugin_register'],
    'Registers a published C++ control surface, compares actual callbacks and validates removal.',async sdk=>{
      const ref=step=>reference('probe-audit-published-surface '+step);
      const provider={nativeSurface:'sdk-audit-surface'};
      let live,direct=false;
      try {
        check(Number(await ref('direct'))>0,'C++ surface registration');
        direct=true;
        same(await ref('send'),'1','native surface receives a broadcast');
        same(await ref('ignore'),'0','native ignoresurf skips the surface');
        await ref('drop');
        direct=false;
        same(await ref('send'),'0','native unregistration stops callbacks');
        same(await ref('publish'),'1','native surface can be published');
        live=await sdk('plugin_register','csurf_inst',provider);
        check(live?.handle,'bridge registered the published C++ surface');
        same(await sdk('plugin_register','csurf_inst',provider).then(()=>null,e=>e.code),
          'REGISTRATION_BUSY','duplicate surface rejected');
        same(await ref('send'),'1','bridge surface receives real SDK events');
        same(await ref('ignore'),'0','native ignoresurf still recognizes the same instance');
        same(await ref('withdraw'),'0','registered provider stays pinned');
        await sdk('plugin_register','-csurf_inst',live);
        live=null;
        same(await ref('send'),'0','unregistration detaches the bridge surface');
        same(await ref('withdraw'),'1','provider can withdraw');
        return {events:1,ignored:0,removed:true};
      } finally {
        if(live) await reaper.native.release(live);
        if(direct) await ref('drop');
        await ref('withdraw');
      }
    });

  await probe('windows-audit-project-time-offset',['projectconfig_var_addr'],
    'Writes positive and negative fractional offsets and compares the visible SDK time offset.',async sdk=>{
      const ref=async step=>(await reference('probe-audit-project-time-offset '+step)).trim().split(/\s+/).map(Number);
      const [offset,saved,reported]=await ref('read');
      check(offset>=0&&Number.isFinite(saved)&&saved===reported,'verified native project offset and initial value');
      const offsets=[];
      try {
        for(const value of [123.25,-82.125]) {
          same(await ref('set '+value),[offset,value,value],'native memory update changes the SDK time offset');
          await ref('set '+saved);
          same(await sdk('projectconfig_var_addr',0,{offset,value}),value,'bridge updates and reads back the offset');
          same(await ref('read'),[offset,value,value],'native storage and public SDK result agree');
          offsets.push(value);
        }
        return {offset,values:offsets};
      } finally {await ref('set '+saved);}
    });


  await probe('windows-audit-evidence-midi-item-null',['CreateNewMIDIItemInProj'],
    'Compares the omitted QN flag with the native SDK and verifies the empty MIDI take.',async sdk=>{
      const expected=(await reference('probe-audit-midi-item-null')).trim().split(/\s+/).map(Number);
      same([expected[0],expected[1],...expected.slice(3)],[1.125,.5,0,0,0],'C++ creates an empty item in seconds');
      const item=await sdk('CreateNewMIDIItemInProj',target,1.125,1.625,null);
      check(item?.handle,'created MIDI item');
      try {
        const take=await native('GetActiveTake',item);
        check(await native('TakeIsMIDI',take),'item has a MIDI take');
        const counts=await native('MIDI_CountEvts',take,null,null,null);
        const observed=[await native('GetMediaItemInfo_Value',item,'D_POSITION'),
          await native('GetMediaItemInfo_Value',item,'D_LENGTH'),Number(counts.returnValue),
          counts.out.notecntOut,counts.out.ccevtcntOut,counts.out.textsyxevtcntOut];
        same(observed,expected,'same native geometry and event counts');
        return {position:observed[0],length:observed[1],events:observed.slice(3)};
      } finally {await native('DeleteTrackMediaItem',target,item);}
    });

  await probe('windows-audit-evidence-stretch-delete',['DeleteTakeStretchMarkers'],
    'Verifies that the null count deletes one marker and an explicit count deletes several.',async sdk=>{
      const expected=(await reference('probe-audit-stretch-delete')).trim().split(/\s+/).map(Number);
      same(expected,[4,1,3,2,1],'native deletion counts');
      const audio=await audioTake(target);
      const count=()=>native('GetTakeNumStretchMarkers',audio.take);
      try {
        for(const value of [.125,.25,.375,.5])
          check((await native('SetTakeStretchMarker',audio.take,-1,value,value))>=0,'create stretch point');
        const observed=[await count(),await sdk('DeleteTakeStretchMarkers',audio.take,0,null),await count(),
          await sdk('DeleteTakeStretchMarkers',audio.take,0,2),await count()];
        same(observed,expected,'same count and surviving marker');
        const tail=await native('GetTakeStretchMarker',audio.take,0,null,null);
        near(tail.out.posOut,.5,'final marker position');
        return {counts:observed,last:tail.out.posOut};
      } finally {await native('DeleteTrackMediaItem',target,audio.item);}
    });

  await probe('windows-audit-evidence-extstate-persist',['DeleteExtState'],
    'Separately inspects volatile deletion and persistent deletion in the isolated REAPER INI file.',async sdk=>{
      const ref=step=>reference('probe-audit-extstate-persist '+step);
      const states=[];
      try {
        for(const persist of [false,true]) {
          same(await ref('seed'),'1 1','C++ seeds both memory and disk');
          const direct=await ref(persist?'persistent':'volatile');
          same(direct,persist?'0 0':'0 1','native persist flag changes disk behavior');
          same(await ref('seed'),'1 1','restore both copies for bridge comparison');
          await sdk('DeleteExtState','ReaWebAuditPersist','DiskKey',persist);
          same(await ref('read'),direct,'same memory and INI result');
          states.push({persist,memory:false,onDisk:direct.endsWith('1')});
        }
        return states;
      } finally {await ref('persistent');}
    });

  await probe('windows-audit-evidence-midi-input-edge',['CreateMIDIInput'],
    'Compares the first out-of-range MIDI input ID with the host result.',async sdk=>{
      const [index,upper,lower]=(await reference('probe-audit-midi-input-outside')).trim().split(/\s+/).map(Number);
      same(index,await native('GetNumMIDIInputs'),'native input count');
      same([upper,lower],[0,0],'C++ returns null outside enumerated devices');
      for(const device of [index,-1]) {
        const result=await sdk('CreateMIDIInput',device).catch(e=>({error:e.code}));
        try {same(result,null,'same SDK null result for device '+device);}
        finally {if(result?.handle) await reaper.native.release(result);}
      }
      return {tested:[index,-1],opened:false};
    });

  await probe('windows-audit-evidence-has-extstate',['HasExtState'],
    'Compares presence, persistence and deletion of a fresh extended state key with the C++ SDK.',async sdk=>{
      const ref=step=>reference('probe-audit-extstate-persist '+step);
      const read=async()=> {
        const expected=await ref('has');
        check(expected==='0' || expected==='1','native presence query');
        const result=await sdk('HasExtState','ReaWebAuditPersist','DiskKey');
        same(result,expected==='1','same native presence result');
        return result;
      };
      const observed=[];
      try {
        for(const step of ['persistent','seed','volatile','seed','persistent']) {
          const stored=await ref(step);
          observed.push({step,present:await read(),persisted:stored.endsWith('1')});
        }
        same(observed.map(({present})=>present),[false,true,false,true,false],'state appears and disappears');
        return observed;
      } finally { await ref('persistent'); }
    });

  await probe('windows-audit-evidence-beats-measures',['TimeMap2_beatsToTime'],
    'Compares absolute beats and beats within an explicitly supplied measure against C++.',async sdk=>{
      const project=(await native('EnumProjects',-1,null,0)).returnValue;
      const values=[];
      for(const [beat,measure] of [[.75,null],[.75,0],[.75,2],[3.5,4],[1.25,-1]]) {
        const nativeValue=Number(await reference('probe-audit-tempo-beats '+[beat,+(measure!==null),measure??0].join(' ')));
        check(Number.isFinite(nativeValue),'native tempo conversion');
        near(await sdk('TimeMap2_beatsToTime',measure===null?0:project,beat,measure),nativeValue,
          'same measure-pointer result',1e-9);
        values.push(nativeValue);
      }
      check(values[2]>values[0],'measure offset affects time');
      return {cases:values.length,values};
    });

  await probe('windows-audit-evidence-localize-formats',['LocalizeString'],
    'Uses a private language pack to check the SDK format-validation flag and fallback.',async sdk=>{
      const rows=[];
      for(const [kind,flags,source,expected] of [
        ['good',0,'SDK name %s','SDK localized %s'],
        ['good',1,'SDK name %s','SDK localized %s'],
        ['bad',0,'SDK number %d','SDK incompatible %s'],
        ['bad',1,'SDK number %d','SDK number %d'],
        ['missing',1,'SDK missing','SDK missing'],
        ['other',0,'SDK name %s','SDK name %s'],
      ]) {
        const direct=await reference('probe-audit-localize '+kind+' '+flags);
        if(kind==='good' && flags===0 && direct===source) blocked('The isolated REAPER did not load the audit language pack.');
        same(direct,expected,'native language-pack result');
        const section=kind==='other'?'reaweb_sdk_audit_missing':'reaweb_sdk_audit';
        const value=await sdk('LocalizeString',source,section,flags);
        same(value,direct,'bridge matches the native format rule');
        rows.push({kind,flags,value});
      }
      return rows;
    });

  await probe('windows-audit-evidence-take-marker-optionals',['SetTakeMarker'],
    'Compares native marker insertion and update with each optional position and color combination.',async sdk=>{
      const read=()=>native('GetNumTakeMarkers',take);
      check(await read()===0,'isolated take with no markers');
      const clear=async()=>{
        for(let index=(await read())-1;index>=0;--index) await native('DeleteTakeMarker',take,index);
      };
      const rows=[];
      try {
        for(const existing of [false,true]) for(let mask=0;mask<4;++mask) {
          const seed=async()=>{
            await clear();
            if(existing) same(await native('SetTakeMarker',take,-1,'control',.125,0x01030102),0,'control marker');
          };
          const index=existing?0:-1;
          await seed();
          const [numbers,label]=(await reference('probe-audit-set-take-marker '+index+' '+mask)).split('|');
          const expected=numbers.trim().split(/\s+/).map(Number);
          check(expected.length===3 && expected.every(Number.isFinite),'valid C++ result');
          await seed();
          const result=await sdk('SetTakeMarker',take,index,'SDK optional marker',
            (mask&1) ? .375 : null,(mask&2) ? 0x0104080c : null);
          same(result,expected[0],'native marker index');
          if(result>=0) {
            const actual=await native('GetTakeMarker',take,result,null,128,null);
            same([actual.returnValue,actual.out.colorOutOptional,actual.out.nameOut],
              [...expected.slice(1),label],'actual marker position, color and name');
          }
          rows.push({existing,mask,result,position:expected[1],color:expected[2]});
        }
        check(rows.some(row=>row.existing&&row.result>=0),'actual marker update');
        return rows;
      } finally {await clear();}
    });

  await probe('windows-audit-evidence-stretch-marker-optionals',['SetTakeStretchMarker'],
    'Compares native auto source mapping, explicit source positions, and updating an existing stretch marker.',async sdk=>{
      const audio=await audioTake(target);
      const ref=async(index,pos,source)=>(await reference('probe-audit-set-stretch-marker '+
        [index,pos,+(source!==null)].join(' '))).trim().split(/\s+/).map(Number);
      const rows=[];
      try {
        for(const existing of [false,true]) for(const source of [null,.21875]) {
          const seed=async()=>{
            const count=await native('GetTakeNumStretchMarkers',audio.take);
            if(count) await native('DeleteTakeStretchMarkers',audio.take,0,count);
            if(existing) same(await native('SetTakeStretchMarker',audio.take,-1,.0625,.09375),0,'control point');
          };
          const index=existing?0:-1;
          const pos=existing ? .25 : .125;
          await seed();
          const expected=await ref(index,pos,source);
          check(expected.length===4 && expected[0]>=0,'native actual stretch point');
          await seed();
          const result=await sdk('SetTakeStretchMarker',audio.take,index,pos,source);
          const actual=await native('GetTakeStretchMarker',audio.take,result,null,null);
          same([result,actual.returnValue,actual.out.posOut,actual.out.srcposOutOptional],expected,
            'actual native stretch position and source frame');
          rows.push({existing,source,position:expected[2],sourcePosition:expected[3]});
        }
        same(rows.find(row=>row.existing&&row.source===null).sourcePosition,.09375,'omitting update source preserves it');
        return rows;
      } finally {await native('DeleteTrackMediaItem',target,audio.item);}
    });

  await probe('windows-audit-evidence-stretch-marker-duplicate',['SetTakeStretchMarker'],
    'Compares duplicate stretch positions with the native SDK without changing the existing marker.',async sdk=>{
      const audio=await audioTake(target);
      try {
        same(await native('SetTakeStretchMarker',audio.take,-1,.125,.21875),0,'existing stretch marker');
        const direct=(await reference('probe-audit-set-stretch-marker -1 .125 0')).trim().split(/\s+/).map(Number);
        same(direct,[-1,0,.125,.21875],'native result and unchanged position');
        same(await sdk('SetTakeStretchMarker',audio.take,-1,.125,null),direct[0],'duplicate position status');
        same(await native('GetTakeNumStretchMarkers',audio.take),1,'duplicate leaves one marker');
        const after=await native('GetTakeStretchMarker',audio.take,0,null,null);
        same([after.out.posOut,after.out.srcposOutOptional],direct.slice(2),'original point retained');
        return {result:direct[0],count:1};
      } finally {await native('DeleteTrackMediaItem',target,audio.item);}
    });

  await probe('windows-audit-evidence-setextstate-storage',['SetExtState'],
    'Verifies the host INI and memory after writing the same state with each persist flag.',async sdk=>{
      const ref=step=>reference('probe-audit-extstate-persist '+step);
      const states=[];
      try {
        for(const persist of [false,true]) {
          same(await ref('persistent'),'0 0','isolated starting state');
          await sdk('SetExtState','ReaWebAuditPersist','DiskKey','REAWEBSDK_PERSIST_SCRATCH',persist);
          const result=await ref('read');
          same(result,persist?'1 1':'1 0','SDK memory and INI agree with the persist flag');
          states.push({persist,memory:true,ini:result.endsWith('1')});
        }
        return states;
      } finally {await ref('persistent');}
    });

  for(const [api,extended] of [['SetEnvelopePoint',false],['SetEnvelopePointEx',true]])
    await probe('windows-audit-evidence-'+api+'-optionals',[api],
      'Compares independent nullable envelope fields and deferred sorting with actual native points.',async sdk=>{
        const env=()=>native('GetFXEnvelope',track,0,0,true);
        const saved=(await native('GetEnvelopeStateChunk',await env(),null,32768,false)).out.strNeedBig;
        const restore=async()=>check(await native('SetEnvelopeStateChunk',await env(),saved,false),'restore envelope');
        const setup=async scope=>{
          const owner=await env();
          const ai=scope>0?await native('InsertAutomationItem',owner,-1,2,4):-1;
          check(scope===0 || ai>=0,'native automation item');
          for(const time of [2.75,3.25])
            check(await native('InsertEnvelopePointEx',owner,ai,time,.375,0,0,false,false),'control envelope point');
          return {owner,index:scope===2?(ai|0x10000000):ai};
        };
        const direct=async (index,sort,mask)=>(await reference('probe-audit-update-envelope '+
          [+extended,index,sort,mask].join(' '))).trim().split(/\s+/).map(Number);
        const results=[];
        try {
          for(const scope of extended?[0,1,2]:[0]) {
            const rounds=(scope===0?[0,1,2,4,8,16,31]:[31]).map(mask=>[mask,0]);
            rounds.push([31,1],[31,2]);
            let changed=0;
            for(const [mask,sort] of rounds) {
              const before=await setup(scope);
              const initial=await direct(before.index,-1,0);
              const expected=await direct(before.index,sort,mask);
              same(expected[0],1,'C++ updates an actual point');
              if(sort===2) await native('Envelope_SortPointsEx',before.owner,before.index);
              await restore();
              const {owner,index}=await setup(scope);
              const fields=[3.375,.625,5,-.25,true].map((value,i)=>mask & (1<<i)?value:null);
              const result=await sdk(api,owner,...(extended?[index]:[]),0,...fields,[null,false,true][sort]);
              const actual=await direct(index,-1,0);
              same([+result,...actual],expected,'actual SDK point fields, scope '+scope+' mask '+mask);
              if(JSON.stringify(initial)!==JSON.stringify(actual)) ++changed;
              else if(mask===0) same(initial,actual,'all omitted fields preserve the point');
              if(sort===2) await native('Envelope_SortPointsEx',owner,index);
              await restore();
            }
            check(changed>0,'actual point data changed');
            results.push({scope,combinations:rounds.length,changed});
          }
          return results;
        } finally {await restore();}
      });

  for(const [api,extended] of [['InsertEnvelopePoint',false],['InsertEnvelopePointEx',true]])
    await probe('windows-audit-evidence-'+api+'-sort',[api],
      'Checks null, explicit sort and deferred sort against actual C++ envelope points.',async sdk=>{
        const env=()=>native('GetFXEnvelope',track,0,0,true);
        const state=(await native('GetEnvelopeStateChunk',await env(),null,32768,false)).out.strNeedBig;
        const restore=async()=>check(await native('SetEnvelopeStateChunk',await env(),state,false),'restore envelope');
        const prepare=async scope=>{
          const owner=await env();
          if (scope===0) return {owner,index:-1};
          const index=await native('InsertAutomationItem',owner,-1,2,4);
          check(index>=0,'native automation item');
          return {owner,index:scope===2?(index|0x10000000):index};
        };
        const inspect=async(index,mode)=>(await reference('probe-audit-insert-envelope '+ [+extended,index,mode].join(' ')))
          .trim().split(/\s+/).map(Number);
        const sort=(owner,index)=>native('Envelope_SortPointsEx',owner,index<0?index:(index & ~0x10000000));
        const signals=[];
        try {
          for(const scope of extended?[0,1,2]:[0]) for(const [mode,flag] of [null,false,true].entries()) {
            const before=await prepare(scope);
            const nativeRows=await inspect(before.index,mode);
            same(nativeRows.slice(0,2),[1,1],'C++ inserted both points at scope '+scope);
            check(nativeRows.length>=12,'C++ returned real points for scope '+scope+', mode '+mode+': '+nativeRows);
            if(flag) await sort(before.owner,before.index);
            await restore();
            const {owner,index}=await prepare(scope);
            for(const time of [3.25,2.75])
              check(await sdk(api,owner,...(extended?[index]:[]),time,.375,5,.25,true,flag),'bridge insertion');
            const points=await inspect(index,-1);
            same(points,nativeRows.slice(2),'SDK timestamps, values, shape, tension and selection');
            const times=points.filter((_,i)=>i%5===0);
            if(scope===0) {
              same(times,flag?[3.25,2.75]:[2.75,3.25],'native point order before explicit sort');
              if(flag) {
                await sort(owner,index);
                same((await inspect(-1,-1)).filter((_,i)=>i%5===0),[2.75,3.25],'deferred points sort on demand');
              }
            } else if(flag) await sort(owner,index);
            signals.push({scope,flag,times});
            await restore();
          }
          return signals;
        } finally { await restore(); }
      });

  await probe('windows-audit-evidence-unbound-accelerator',['kbd_translateAccelerator'],
    'Verifies the native return and lack of transport action for an unbound keyboard message.',async sdk=>{
      const hwnd=await native('GetMainHwnd');
      const section=await native('SectionFromUniqueID',0);
      const oldPlay=await native('GetPlayState');
      const expected=Number(await reference('probe-audit-unbound-accelerator'));
      if(expected!==0) blocked('The isolated host has a binding for F24.');
      const result=await sdk('kbd_translateAccelerator',hwnd,{key:135,down:true},section);
      same(result,expected,'native unbound keyboard status');
      same(await native('GetPlayState'),oldPlay,'transport unchanged');
      return {key:'F24',handled:result};
    });

  for(const [api,suffix] of [['kbd_OnMidiEvent','event-device'],['kbd_OnMidiList','list-device'],
    ['kbd_processMidiEventActionEx','action-window']])
    await probe('windows-audit-evidence-midi-'+suffix,[api],
      'Checks an unbound MIDI note and a bound note with an explicit device or window.',async sdk=>{
        const section=await native('SectionFromUniqueID',0);
        check(await native('CountActionShortcuts',section,40297)>0,'isolated MIDI binding');
        let device=-1,window=null;
        if(suffix==='action-window') window=await native('GetMainHwnd');
        else {
          const count=await native('GetNumMIDIInputs');
          for(let i=0;i<count;++i) {
            const name=await native('GetMIDIInputNameNoAlias',i,null,256);
            if(name.returnValue) {device=i;break;}
          }
          if(device<0) blocked('No enumerated Windows MIDI input for a nonnegative device index.');
        }
        const emit=async bound=>{
          const event={frameOffset:0,bytes:[144,bound?94:95,100]};
          if(suffix==='action-window') return sdk(api,event,section,window);
          if(suffix==='event-device') return sdk(api,event,device);
          const list=await native('MIDI_eventlist_Create');
          try {
            if(bound) await native('method',list,'AddItem',{frameOffset:0,bytes:[144,95,100]});
            await native('method',list,'AddItem',event);
            return await sdk(api,list,device);
          } finally {await native('MIDI_eventlist_Destroy',list);}
        };
        await native('SetOnlyTrackSelected',track);
        try {
          const unbound=await emit(false);
          same(await native('CountSelectedTracks',0),1,'unbound note leaves selection alone');
          const bound=await emit(true);
          await until(()=>native('CountSelectedTracks',0),count=>count===0,'MIDI-bound action affected the actual project');
          if(suffix==='action-window') same([unbound,bound],[false,true],'SDK dispatch result');
          return {device,explicitWindow:Boolean(window),unbound,bound};
        } finally {await native('SetOnlyTrackSelected',track);}
      });

  await probe('windows-audit-evidence-untyped-config',['get_config_var'],
    'Confirms that a native configuration name outside the typed bridge list resolves in C++.',async(sdk,mode,record)=>{
      const [name,size]=(await reference('probe-audit-config-untyped')).trim().split(' ');
      check(name&&Number(size)>0,'C++ returns a live config address and byte size');
      const code=await sdk('get_config_var',name,null).then(()=>null,e=>e.code);
      same(code,'INVALID_ARGUMENT','unknown native layout is blocked by the bridge');
      record('get_config_var',[name,null],{bridge:code,sdkSize:Number(size)});
      return {name,size:Number(size),bridge:code};
    });

  await probe('windows-audit-evidence-config-undo-mask',['get_config_var'],
    'Reads the documented undo mask as a signed scalar and compares the actual host bytes and size.',async sdk=>{
      const [found,size,value]=(await reference('probe-audit-config-scalar undomask')).split(' ').map(Number);
      same([found,size],[1,4],'native undo mask as int32');
      const actual=await sdk('get_config_var','undomask',null);
      same([actual.returnValue,actual.out.szOut],[value,size],'same typed undo mask value and size');
      return {key:'undomask',value,size};
    });

  await probe('windows-audit-evidence-process-edge',['ExecProcess'],
    'Compares a real positive timeout and a failed executable launch with the native SDK.',async sdk=>{
      if(!processEdges) blocked('Requires the isolated Windows command fixtures and prompt handler.');
      const observed=[];
      for(const [kind,timeout] of [['timeout',75],['missing',0]]) {
        const direct=await reference('probe-audit-exec-edge '+kind);
        const [elapsedText,response]=direct.split('|');
        const duration=Number(elapsedText);
        check(Number.isFinite(duration) && /^(null|hex:(?:[0-9a-f]{2})*)$/.test(response),'C++ process outcome for '+kind);
        const expected=response==='null'?null:new TextDecoder().decode(
          Uint8Array.from(response.slice(4).match(/../g) ?? [],byte=>parseInt(byte,16)));
        if(kind==='timeout') {
          check(duration>=60 && duration<1400 && !expected?.includes('REAWEB_SLOW_PROCESS_DONE'),
            'C++ hit the deadline before the controlled process completed');
        }
        const result=await sdk('ExecProcess',processEdges[kind],timeout);
        same(result,expected,'bridge matches the host process outcome for '+kind);
        observed.push({kind,timeout,nativeMilliseconds:duration,result});
      }
      return observed;
    });

  await probe('windows-audit-indexed-colors',['GetColorThemeStruct'],
    'Checks batched SDK scalar indices, identical duplicates and omitted native font slots.',async sdk=>{
      const indices=[0,39,229,238,198,2048,39];
      const [bytes,...expected]=(await reference('probe-audit-indexed-colors')).trim().split(/\s+/)
        .map(value=>value==='null'?null:Number(value));
      const actual=await sdk('GetColorThemeStruct',{indices});
      same(actual.out.szOut,bytes,'host structure size');
      same(actual.returnValue,expected,'same indexed SDK fields');
      check(actual.returnValue.slice(0,4).every(Number.isInteger),'actual scalar fields');
      same(actual.returnValue.slice(4,6),[null,null],'font and missing slots omitted');
      return {indices,values:actual.returnValue,bytes};
    });

  await probe('windows-audit-evidence-grid-optionals',['GetSetProjectGrid'],
    'Compares each nullable grid pointer and verifies the persisted grid after partial writes.',async sdk=>{
      const api='GetSetProjectGrid';
      const keys=['divisionInOutOptional','swingmodeInOutOptional','swingamtInOutOptional'];
      const direct=async (set,mask,data)=>(await reference('probe-audit-grid-optionals '+ [+set,mask,...data].join(' ')))
        .trim().split(/\s+/).map(Number);
      const read=()=>direct(false,7,[0,0,0]);
      const original=(await read()).slice(1);
      same(original.length,3,'native grid preset');
      const preset=[.25,1,.125];
      const value=[.125,3,-.25];
      const changes=[];
      try {
        for(let mask=0;mask<8;++mask) {
          await direct(true,7,preset);
          const expectedRead=await direct(false,mask,[0,0,0]);
          const actualRead=await sdk(api,0,false,...keys.map((_,i)=>(mask & 1<<i)?0:null));
          same([actualRead.returnValue,...keys.map(key=>actualRead.out[key])],
            [expectedRead[0],...keys.map((_,i)=>(mask & 1<<i)?expectedRead[i+1]:null)],'partial grid read');
          const expectedWrite=await direct(true,mask,value);
          const expectedState=await read();
          await direct(true,7,preset);
          const actualWrite=await sdk(api,0,true,...keys.map((_,i)=>(mask & 1<<i)?value[i]:null));
          same([actualWrite.returnValue,...keys.map(key=>actualWrite.out[key])],
            [expectedWrite[0],...keys.map((_,i)=>(mask & 1<<i)?expectedWrite[i+1]:null)],'partial grid write');
          same(await read(),expectedState,'grid persists exactly as in the C++ partial update');
          changes.push({mask,state:expectedState});
        }
        check(changes.some(({state})=>state[1]===.125),'actual grid division changed');
        return changes;
      } finally { await direct(true,7,original); }
    });

  await probe('windows-audit-evidence-theme-flags',['GetThemeColor'],
    'Compares theme key reads with and without color transformation and an unknown key.',async sdk=>{
      const key='col_tr1_bg';
      const temp=0x00598712;
      const original=await native('GetThemeColor',key,1);
      check(original>=0,'live stock color key');
      try {
        const current=await native('SetThemeColor',key,temp,0);
        check(current>=0,'temporary theme color');
        const colors=await reference('probe-audit-theme-flags live').then(value=>value.split(' ').map(Number));
        same(colors,[current,original],'SDK exposes the active override and the original theme value');
        check(colors[0]!==colors[1],'the two SDK flag modes yield different colors after the override');
        same([await sdk('GetThemeColor',key,0),await sdk('GetThemeColor',key,1)],colors,'both SDK flags');
        const invalid='reaw_sdk_no_such_color';
        const missing=await reference('probe-audit-theme-flags missing').then(value=>value.split(' ').map(Number));
        same(missing,[-1,-1],'native unknown color');
        same([await sdk('GetThemeColor',invalid,0),await sdk('GetThemeColor',invalid,1)],missing,'unknown color flags');
        return {colors,missing};
      } finally { await native('SetThemeColor',key,-1,1); }
    });

  await probe('windows-audit-evidence-set-theme-reset',['SetThemeColor'],
    'Verifies the default transform flag, restoration to theme defaults, and an unknown key.',async sdk=>{
      const key='col_tr1_bg';
      const read=async()=>(await reference('probe-audit-theme-flags live')).split(' ').map(Number);
      const original=await read();
      check(original.length===2 && original[0]>=0,'stock theme color');
      try {
        const current=await sdk('SetThemeColor',key,0x00598712,0);
        same(current,(await read())[0],'SDK returned the effective transformed override');
        check(current!==original[0],'actual theme color changed');
        const reset=await sdk('SetThemeColor',key,-1,1);
        same(await read(),original,'reset restores both C++ reads of the theme color');
        same(reset,original[0],'SDK returns the restored color');
        same(await sdk('SetThemeColor','reaw_sdk_no_such_color',0x00598712,0),-1,'unknown theme key');
        return {current,reset,unknown:-1};
      } finally {await native('SetThemeColor',key,-1,1);}
    });

  await probe('windows-audit-large-triangle',['LICE_FillConvexPolygon'],
    'Verifies visible pixels for a clipped large triangle with bounded edge slopes.',async sdk=>{
      const expected=(await reference('probe-audit-large-triangle')).trim().split(/\s+/).map(Number);
      check(expected.length===2&&expected[1]>0,'C++ draws visible pixels');
      const dst=await native('LICE_CreateBitmap',0,24,8);
      try {
        await native('LICE_Clear',dst,0xff705038);
        await sdk('LICE_FillConvexPolygon',dst,[4,-20000000,20000000],[-16,20000000,40000000],3,0xff123456,1,0);
        const pixels=await native('method',dst,'ReadPixels',0,0,24,8);
        const actual=[bitmapDigest(pixels),pixels.filter(p=>p!==0xff705038).length];
        same(actual,expected,'SDK triangle pixels');
        return {hash:actual[0],changed:actual[1]};
      } finally {await native('LICE__Destroy',dst);}
    });

  await probe('windows-audit-project-ripple-write',['projectconfig_var_addr'],
    'Matches all three ripple states and restores the original mode.',async sdk=>{
      const ref=async action=>(await reference('probe-audit-ripple '+action)).trim().split(/\s+/).map(Number);
      const commands=[40309,40310,40311];
      const [offset,saved]=await ref('read');
      check(offset>=0&&saved>=0&&saved<=2,'SDK ripple field and initial mode');
      const observed=[];
      try {
        for(const value of [0,1,2]) {
          same(await ref('set '+value),[offset,value],'C++ sets the mode');
          await ref('set '+((value+1)%3));
          same(await sdk('projectconfig_var_addr',0,{offset,value}),value,'bridge sets the same mode');
          same(await ref('read'),[offset,value],'native project field observes the update');
          same(await native('GetToggleCommandStateEx',0,commands[value]),1,'host action switch reflects the mode');
          observed.push(value);
        }
        return {offset,modes:observed};
      } finally {await ref('set '+saved);}
    });

  await probe('windows-audit-owned-export-implicit-provider',['plugin_getapi'],
    'Invokes a document-owned export using the provider retained by its registration.',async sdk=>{
      const ref=step=>reference('probe-audit-dotted-api '+step);
      const name='ReaWebAudit.Public-Call',provider='sdk-audit-callable';
      const query={name,mode:'invoke',args:[41]};
      let live;
      try {
        same(await ref('publish'),'1','publish provider');
        live=await native('plugin_register','API_'+name,{nativeApi:provider});
        check(live?.handle,'register owned export');
        const value=Number(await ref('direct'));
        same(value,42,'real C++ export result');
        same(await sdk('plugin_getapi',query),{value},'provider is obtained from the live registration');
        await reaper.native.release(live);
        live=null;
        same(await sdk('plugin_getapi',query).then(()=>null,e=>e.code),'NATIVE_UNAVAILABLE','removed export cannot be called');
        same(await ref('withdraw'),'1','provider released');
        return {value,removed:true};
      } finally {
        if(live) await reaper.native.release(live);
        await ref('withdraw');
      }
    });

  await probe('windows-audit-managed-wide-write',['PCM_Sink_CreateEx'],
    'Writes 128 frames through a managed planar buffer with offset and spacing and compares PCM plus peak files.',async(sdk,mode)=>{
      const ref=command=>reference('probe-audit-'+command);
      const direct='sdk-direct-wide-peaks.wav',out='sdk-bridge-managed-wide-'+mode+'.wav';
      const peaks=async file=>Number(await ref('wide-peaks-size '+file));
      const channels=160,frames=128,plane=256,count=channels*plane;
      await ref('wide-sink-peaks');
      const directPeaks=await until(()=>peaks(direct),n=>n>0,'C++ peak file',12);
      const buffer=await native('realloc_cmd_register_buf',null,count*8);
      let sink;
      try {
        sink=await sdk('PCM_Sink_CreateEx',0,directory+'/'+out,[101,118,97,119],4,channels,48000,true);
        check(sink?.handle,'wide PCM output with peaks');
        for(let i=0;i<count;i+=2048) {
          const values=Array.from({length:Math.min(2048,count-i)},(_,j)=>
            (i+j)%2 ? (Math.floor((i+j)/plane)%2?.25:.125) : 0);
          await native('method',buffer,'WriteDoubles',i*8,values);
        }
        same(await resourceMethod(mode,sink,'WriteDoubles',{buffer,samples:channels*(plane-1)},frames,channels,1,2)
          .then(()=>null,e=>e.code),'INVALID_ARGUMENT','undersized planes are rejected');
        for(let i=0;i<4;i++) await resourceMethod(mode,sink,'WriteDoubles',{buffer,samples:count},frames,channels,1,2);
        await reaper.native.release(sink);
        sink=null;
      } finally {
        if(sink) await reaper.native.release(sink);
        await reaper.native.release(buffer);
      }
      const actualPeaks=await until(()=>peaks(out),n=>n>0,'managed-write peak file',12);
      same(actualPeaks,directPeaks,'same peak file extent');
      const inspect=async file=>{
        const data=Uint8Array.from(await reaper.fs.readBinary(file));
        const v=new DataView(data.buffer);
        for(let p=12;p+8<=data.length;){
          const n=v.getUint32(p+4,true);
          check(p+8+n<=data.length,'bounded PCM chunk');
          if(String.fromCharCode(...data.subarray(p,p+4))==='data')
            return {bytes:n,digest:bitmapDigest(data.subarray(p+8,p+8+n))};
          p+=8+n+(n&1);
        }
        throw Error('WAVE data chunk is missing');
      };
      const actual=await inspect(out);
      same(actual,await inspect(direct),'identical native PCM frames');
      check(actual.bytes>0,'PCM samples were written');
      return {framesPerWrite:frames,...actual,peakBytes:actualPeaks};
    });

  await probe('windows-audit-background-outside-band',['WDL_VirtualWnd_ScaledBlitBG'],
    'Compares a left outside band wider than the corresponding inner margin.',async sdk=>{
      const expected=(await reference('probe-audit-background-outside-band')).trim().split(/\s+/).map(Number);
      check(expected.length===2&&expected[1]===0xffeeaa11,'native band draws outside the destination rectangle');
      const src=await native('LICE_CreateBitmap',0,12,12),dst=await native('LICE_CreateBitmap',0,20,15);
      try {
        await native('LICE_Clear',src,0xff123456);
        await native('LICE_FillRect',src,1,0,3,12,0xffeeaa11,1,0);
        await native('LICE_Clear',dst,0xff705038);
        await sdk('WDL_VirtualWnd_ScaledBlitBG',dst,{bitmap:src,margins:[3,3,3,3],outside:[4,1,1,1]},
          4,3,8,7,4,3,8,7,1,0);
        const pixels=await native('method',dst,'ReadPixels',0,0,20,15);
        const actual=[bitmapDigest(pixels),pixels[5*20+2]];
        same(actual,expected,'same outer band and drawing pixels');
        return {digest:actual[0],leftOutside:actual[1]};
      } finally {await native('LICE__Destroy',src);await native('LICE__Destroy',dst);}
    });

  for(const variant of ['horizontal','vertical','both','scaled','left-edge','bottom-edge','corner','scaled-corner',
    'span-guard']) await probe(
    `windows-audit-background-extreme-center-${variant}`,['WDL_VirtualWnd_ScaledBlitBG'],
    'Compares visible interior slices of very large backgrounds with native WDL pixels.',async(sdk,mode,record)=>{
      const limited=variant.endsWith('-guard'), scaled=variant==='scaled'||variant==='scaled-corner';
      const left=variant==='left-edge', bottom=variant==='bottom-edge';
      const corner=variant==='corner'||variant==='scaled-corner', spanGuard=variant==='span-guard';
      const farX=variant!=='vertical'&&!bottom, farY=variant==='vertical'||variant==='both'||bottom||corner;
      const expected=limited?null:(await reference('probe-audit-background-extreme-center '+variant)).trim().split(/\s+/).map(Number);
      if(!limited) check(expected.length===2 && expected[1]>0,'C++ drew the center');
      const src=await native('LICE_CreateBitmap',0,16,16),dst=await native('LICE_CreateBitmap',scaled?1:0,32,16);
      try {
        if(scaled) same(await native('method',dst,'SetDrawingScale',384),384,'destination scale');
        await native('LICE_Clear',src,0xff335577);
        await native('LICE_FillRect',src,4,4,8,8,0xffa14264,1,0);
        await native('LICE_FillRect',src,7,7,3,3,0xff8080cc,1,0);
        if(left||bottom||corner) {
          await native('LICE_FillRect',src,1,0,2,16,0xffda6020,1,0);
          await native('LICE_FillRect',src,0,bottom?14:13,16,bottom?1:2,0xff209060,1,0);
          await native('LICE_FillRect',src,0,1,16,2,0xff5836e0,1,0);
        }
        await native('LICE_Clear',dst,0xff102030);
        const spec={bitmap:src,margins:[3,3,3,3],outside:[1,1,1,1]};
        const args=[dst,spec,farX&&!left&&!corner?-1000000000:0,farY&&!corner?(bottom?-1800000000:-900000000):0,
          farX?2000000032:32,farY?1800000016:16,spanGuard?-1500000000:left||corner?0:4,bottom?11:corner?0:3,
          spanGuard?1500000024:20,bottom?5:9,1,0];
        if(limited) {
          const error=await sdk('WDL_VirtualWnd_ScaledBlitBG',...args).then(()=>null,e=>e);
          check(error?.code==='INVALID_ARGUMENT' && error.message.includes('destination exceeds WDL arithmetic'),
            'exterior or unrepresentable clipping remains guarded');
          record('WDL_VirtualWnd_ScaledBlitBG',args,error.code);
        } else await sdk('WDL_VirtualWnd_ScaledBlitBG',...args);
        const pixels=await native('method',dst,'ReadPixels',0,0,scaled?48:32,scaled?24:16);
        const changed=pixels.filter(pixel=>pixel!==0xff102030).length;
        if(limited) same(changed,0,'rejected background did not draw');
        else {
          same([bitmapDigest(pixels),changed],expected,'matching rendered and surrounding SDK pixels');
          if(left||bottom||corner) check(pixels.includes(bottom?0xff209060:0xffda6020) && pixels.includes(0xff335577),
            'interior margin and center both rendered');
        }
        return {variant,changed,digest:bitmapDigest(pixels)};
      } finally {await native('LICE__Destroy',src);await native('LICE__Destroy',dst);}
    });

  for(const variant of [
    'rows','columns','advisory-half','scaled-exterior',
    'overlap-rows','overlap-columns-add','overlap-rows-outside','overlap-int-guard'
  ]) await probe(
    `windows-audit-background-redistributed-${variant}`,['WDL_VirtualWnd_ScaledBlitBG'],
    'Compares WDL margin redistribution when one background dimension is narrower than its margins.',async(sdk,mode,record)=>{
      const limited=variant==='overlap-int-guard', overlap=variant.startsWith('overlap-');
      const add=variant==='overlap-columns-add', outside=variant==='overlap-rows-outside';
      const half=variant==='advisory-half', scaled=add||variant==='scaled-exterior';
      const columns=scaled||variant==='columns';
      const expected=limited?null:(await reference('probe-audit-background-redistributed '+variant)).trim().split(/\s+/).map(Number);
      if(!limited) check(expected.length===2 && expected[1]>0,'C++ drew after redistribution');
      const src=await native('LICE_CreateBitmap',0,16,16),dst=await native('LICE_CreateBitmap',scaled||half||overlap?1:0,32,16);
      const base=0xff102030, center=0xff335577,left=0xffda6020,right=0xff5836e0,top=0xff209060,bottom=0xffcf3050;
      try {
        if(scaled) same(await native('method',dst,'SetDrawingScale',384),384,'drawing scale');
        if(half||overlap) {
          const advisory=half?128:384;
          same(await native('method',dst,'SetAdvisoryScaling',advisory),advisory,'advisory scale');
        }
        await native('LICE_Clear',src,center);
        await native('LICE_FillRect',src,1,0,4,16,left,1,0);
        await native('LICE_FillRect',src,12,0,3,16,right,1,0);
        await native('LICE_FillRect',src,0,1,16,4,top,1,0);
        await native('LICE_FillRect',src,0,12,16,3,bottom,1,0);
        await native('LICE_Clear',dst,base);
        const spec={bitmap:src,margins:columns?[5,3,4,3]:[3,5,3,4],
          outside:scaled||limited?[2,1,2,1]:outside?[1,2,1,2]:[1,1,1,1]};
        const narrow=overlap?5:half?4:3;
        const blend=add?1:outside?0x20000000:0;
        const args=[dst,spec,limited?-2147483648:columns?4:-1000000000,columns?-900000000:4,
          limited?2147483647:columns?narrow:2000000032,columns?1800000016:narrow,
          limited?-5:4,columns?3:4,limited?4:columns?narrow:20,columns?9:narrow,add?0.5:1,blend];
        if(limited) {
          const error=await sdk('WDL_VirtualWnd_ScaledBlitBG',...args).then(()=>null,e=>e);
          check(error?.code==='INVALID_ARGUMENT' && error.message.includes('destination exceeds WDL arithmetic'),
            'signed overflow of exterior coordinates remains guarded');
          record('WDL_VirtualWnd_ScaledBlitBG',args,error.code);
        } else await sdk('WDL_VirtualWnd_ScaledBlitBG',...args);
        const pixels=await native('method',dst,'ReadPixels',0,0,scaled?48:32,scaled?24:16);
        const changed=pixels.filter(pixel=>pixel!==base).length;
        const digest=bitmapDigest(pixels);
        if(limited) same(changed,0,'overlap guard left the bitmap intact');
        else {
          same([digest,changed],expected,'matching native redistribution raster');
          if(!add&&!outside)
            check((columns?[left,right]:[top,bottom]).every(color=>pixels.includes(color)),'both redistributed margins visible');
          if(outside)
            check(pixels.slice(4*32,9*32).every(pixel=>pixel===base),'outside-only leaves the interior untouched');
          if(half) check(pixels.includes(center),'advisory scale leaves a visible center');
        }
        return {variant,changed,digest};
      } finally {await native('LICE__Destroy',src);await native('LICE__Destroy',dst);}
    });

  for(const variant of ['leading','trailing','outside-only','inside-only','skip-sides','overflow-guard']) await probe(
    `windows-audit-background-extreme-bands-${variant}`,['WDL_VirtualWnd_ScaledBlitBG'],
    'Matches exterior band colors, region flags, and integer bounds with the C++ SDK.',async(sdk,mode,record)=>{
      const limited=variant==='overflow-guard', trailing=variant==='trailing'||variant==='skip-sides';
      const flags={'outside-only':0x20000000,'inside-only':0x10000000,'skip-sides':0x40000000}[variant]||0;
      const expected=limited?null:(await reference('probe-audit-background-extreme-bands '+variant)).trim().split(/\s+/).map(Number);
      if(!limited) check(expected.length===7 && expected[1]>0,'C++ drew the expected bands');
      const src=await native('LICE_CreateBitmap',0,16,16),dst=await native('LICE_CreateBitmap',0,32,16);
      const base=0xff102030, left=0xffda6020, top=0xff209060,right=0xff5836e0,bottom=0xffcf3050;
      try {
        await native('LICE_Clear',src,0xff335577);
        await native('LICE_FillRect',src,1,0,1,16,left,1,0);
        await native('LICE_FillRect',src,14,0,1,16,right,1,0);
        await native('LICE_FillRect',src,0,1,16,1,top,1,0);
        await native('LICE_FillRect',src,0,14,16,1,bottom,1,0);
        await native('LICE_Clear',dst,base);
        const spec={bitmap:src,margins:[3,3,3,3],outside:[2,2,2,2]};
        const args=[dst,spec,trailing?-2000000000:4,trailing?-1800000000:4,
          limited?2147483643:trailing?2000000024:2000000032,trailing?1800000012:12,
          trailing?6:4,trailing?5:4,trailing?18:20,trailing?7:9,1,flags];
        if(limited) {
          const error=await sdk('WDL_VirtualWnd_ScaledBlitBG',...args).then(()=>null,e=>e);
          check(error?.code==='INVALID_ARGUMENT' && error.message.includes('destination exceeds WDL arithmetic'),
            'the exterior plus destination endpoint must fit in a signed integer');
          record('WDL_VirtualWnd_ScaledBlitBG',args,error.code);
        } else await sdk('WDL_VirtualWnd_ScaledBlitBG',...args);
        const pixels=await native('method',dst,'ReadPixels',0,0,32,16);
        const changed=pixels.filter(pixel=>pixel!==base).length;
        const samples=[[3,7],[8,3],[24,7],[8,12],[8,7]].map(([x,y])=>pixels[y*32+x]);
        const digest=bitmapDigest(pixels);
        if(limited) same(changed,0,'overflow guard left the bitmap intact');
        else {
          same([digest,changed,...samples],expected,'pixel comparison against the native bands');
          if(trailing) same(samples.slice(2,4),[variant==='skip-sides'?base:right,bottom],'right and bottom band flags');
          else same(samples.slice(0,2),variant==='inside-only'?[base,base]:[left,top],'left and top band flags');
          same(samples[4]===base,variant==='outside-only','interior drawing flag');
        }
        return {variant,changed,digest,samples};
      } finally {await native('LICE__Destroy',src);await native('LICE__Destroy',dst);}
    });

  await probe('windows-audit-evidence-background-result',['WDL_VirtualWnd_ScaledBlitBG'],
    'Compares the native boolean and pixels for visible, disjoint, empty and zero-alpha clips.',async sdk=>{
      const expected=JSON.parse(await reference('probe-audit-background-result matrix'));
      const src=await native('LICE_CreateBitmap',0,6,6), dst=await native('LICE_CreateBitmap',0,12,8);
      try {
        await native('LICE_Clear',src,0xff123456);
        const actual=[];
        for(const [x,width,alpha] of [[1,5,1],[13,5,1],[1,0,1],[1,5,0]]) {
          await native('LICE_Clear',dst,0xff705038);
          const status=await sdk('WDL_VirtualWnd_ScaledBlitBG',dst,src,1,1,8,6,x,1,width,5,alpha,0);
          const pixels=await native('method',dst,'ReadPixels',0,0,12,8);
          actual.push([status,pixels.filter(color=>color!==0xff705038).length]);
        }
        same(actual,expected,'native boolean and pixels for each clip');
        check(actual[0][1]>0,'visible clip paints actual pixels');
        return {actual};
      } finally { await native('LICE__Destroy',src); await native('LICE__Destroy',dst); }
    });

  await probe('windows-audit-evidence-background-return-byte',['WDL_VirtualWnd_ScaledBlitBG'],
    'Compares pixels and records the host return byte for the SDK bool contract.',async sdk=>{
      const raw=JSON.parse(await reference('probe-audit-background-result raw'));
      const src=await native('LICE_CreateBitmap',0,6,6), dst=await native('LICE_CreateBitmap',0,12,8);
      try {
        await native('LICE_Clear',src,0xff123456);
        const actual=[];
        for(const [x,width,alpha] of [[1,5,1],[13,5,1],[1,0,1],[1,5,0]]) {
          await native('LICE_Clear',dst,0xff705038);
          const value=await sdk('WDL_VirtualWnd_ScaledBlitBG',dst,src,1,1,8,6,x,1,width,5,alpha,0);
          const pixels=await native('method',dst,'ReadPixels',0,0,12,8);
          actual.push([value,pixels.filter(color=>color!==0xff705038).length]);
        }
        same(actual.map(row=>row[1]),raw.map(row=>row[1]),'same pixel changes regardless of return byte');
        check(actual[0][1]>0,'positive drawing control');
        return {raw,actual};
      } finally {await native('LICE__Destroy',src);await native('LICE__Destroy',dst);}
    });

  for (const variant of ['disjoint','sliced','wide']) await probe(
    'windows-audit-evidence-background-'+(variant==='disjoint'?variant:variant+'-disjoint'),['WDL_VirtualWnd_ScaledBlitBG'],
    'Compares background returns and pixels for nonintersecting clips.',async sdk=>{
      const expected=JSON.parse(await reference('probe-audit-background-result '+variant));
      const sliced=variant==='sliced';
      const src=await native('LICE_CreateBitmap',0,sliced?12:6,sliced?10:6), dst=await native('LICE_CreateBitmap',0,12,8);
      try {
        await native('LICE_Clear',src,0xff123456);
        const actual=[];
        const clips=variant==='wide'?[[2048,1,5,5],[-2048,1,5,5],[1,2048,5,5],[1,-2048,5,5],[16000,1,5,5]]:
          [[13,1,5,5],[9,1,4,5],[-6,1,6,5],[1,-6,5,6],[1,7,5,2],[1,11,5,3]];
        if(sliced) clips.push([2048,1,5,5],[1,1,0,5]);
        const background=sliced?{bitmap:src,margins:[3,3,3,3],outside:[1,1,1,1]}:src;
        for(const args of clips) {
          await native('LICE_Clear',dst,0xff705038);
          const value=await sdk('WDL_VirtualWnd_ScaledBlitBG',dst,background,1,1,8,6,...args,1,0);
          const pixels=await native('method',dst,'ReadPixels',0,0,12,8);
          actual.push([value,pixels.filter(pixel=>pixel!==0xff705038).length]);
        }
        same(actual,expected,'native boolean and pixels for each disjoint clip');
        return {actual};
      } finally { await native('LICE__Destroy',src); await native('LICE__Destroy',dst); }
    });

  await probe('windows-audit-background-signed-margins',['WDL_VirtualWnd_ScaledBlitBG'],
    'Uses the original WDL whole-image mode when one signed margin is negative.',async sdk=>{
      const expected=(await reference('probe-audit-background-signed-margins')).trim().split(/\s+/).map(Number);
      check(expected.length===2&&expected[1]===20,'native draw changes the requested clip');
      const src=await native('LICE_CreateBitmap',0,4,4),dst=await native('LICE_CreateBitmap',0,12,8);
      try {
        await native('LICE_Clear',src,0xff123456);
        await native('LICE_Clear',dst,0xff705038);
        await sdk('WDL_VirtualWnd_ScaledBlitBG',dst,{bitmap:src,margins:[-1,20,3,3],outside:[-20,0,0,0]},
          1,1,9,6,2,2,5,4,1,0);
        const pixels=await native('method',dst,'ReadPixels',0,0,12,8);
        const result=[bitmapDigest(pixels),pixels.filter(c=>c!==0xff705038).length];
        same(result,expected,'same whole-image rendering');
        return {hash:result[0],changed:result[1]};
      } finally { await native('LICE__Destroy',src); await native('LICE__Destroy',dst); }
    });

  await probe('windows-audit-metronome-flags',['projectconfig_var_addr'],
    'Compares writes to the five snapshotted metronome bits with the live SDK project configuration.',async sdk=>{
      const ref=async action=>(await reference('probe-audit-metronome-flags '+action)).trim().split(/\s+/).map(Number);
      const [offset,saved]=await ref('read');
      check(offset>=0&&Number.isInteger(saved),'native metronome field and storage exist');
      const desired=(saved&31)^3;
      try {
        const [checked,expected]=await ref('set '+desired);
        same(checked,offset,'confirmed native field');
        same(expected&31,desired,'raw SDK memory sets the five flags');
        same(expected&~31,saved&~31,'unrelated bits preserved');
        const state=await native('GetToggleCommandStateEx',0,40364);
        await ref('set '+(saved&31));
        same(await sdk('projectconfig_var_addr',0,{offset,value:desired}),expected,'bridge returns actual updated flags');
        same(await ref('read'),[offset,expected],'C++ reads the persisted bridge flags');
        same(await native('GetToggleCommandStateEx',0,40364),state,'matches host metronome action state');
        same(await sdk('projectconfig_var_addr',0,{offset,value:32}).then(()=>null,e=>e.code),
          'INVALID_ARGUMENT','bits outside the documented mask are rejected');
        return {offset,flags:desired,state};
      } finally { await ref('set '+(saved&31)); }
    });

  await probe('windows-audit-osc-nonzero-tail',['SendLocalOscMessage'],
    'Sends a complete command with an additional nonzero aligned word to the host OSC parser.',async sdk=>{
      const ref=action=>reference('probe-osc-lifetime '+action);
      const packet=[47,112,108,97,121,0,0,0,44,102,0,0,63,128,0,0,120,121,122,0];
      const playing=async()=>Boolean((await native('GetPlayState'))&1);
      const handler=await native('CreateLocalOscHandler',null,'queue');
      try {
        check((await ref('open')).startsWith('1 '),'native OSC handler');
        await native('OnStopButton');
        same(Number(await ref('nonzero-tail')),packet.length,'native packet extent');
        await until(playing,Boolean,'C++ playback with trailing packet bytes',12);
        await native('OnStopButton');
        await sdk('SendLocalOscMessage',handler,packet,packet.length);
        await until(playing,Boolean,'bridge playback with trailing packet bytes',12);
        const truncated=packet.slice(0,12);
        same(await sdk('SendLocalOscMessage',handler,truncated,truncated.length).then(()=>null,e=>e.code),
          'INVALID_ARGUMENT','a missing float argument is rejected');
        return {bytes:packet.length,playing:true};
      } finally { await ref('close'); await native('OnStopButton'); await native('DestroyLocalOscHandler',handler); }
    });

  await probe('windows-audit-wide-sink-peaks',['PCM_Sink_CreateEx'],
    'Compares 160-channel WAVE data and generated peak files with buildpeaks enabled.',async(sdk,mode)=>{
      const direct='sdk-direct-wide-peaks.wav',out='sdk-bridge-wide-peaks-'+mode+'.wav';
      const peaks=async file=>Number(await reference('probe-audit-wide-peaks-size '+file));
      await reference('probe-audit-wide-sink-peaks');
      const expectedPeaks=await until(()=>peaks(direct),size=>size>0,'C++ writes an actual peak file',12);
      const sink=await sdk('PCM_Sink_CreateEx',0,directory+'/'+out,[101,118,97,119],4,160,48000,true);
      check(sink?.handle,'wide sink with peak building opened');
      try {
        const block=mode==='run'?16:128;
        const samples=Array.from({length:160},(_,i)=>Array(block).fill(i&1?.25:.125));
        for(let i=0;i<512/block;i++) await resourceMethod(mode,sink,'WriteDoubles',samples,block,160,0,1);
      } finally { await reaper.native.release(sink); }
      const actualPeaks=await until(()=>peaks(out),size=>size>0,'bridge writes an actual peak file',12);
      same(actualPeaks,expectedPeaks,'same peak file extent');
      const inspect=async name=>{
        const bytes=Uint8Array.from(await reaper.fs.readBinary(name));
        const view=new DataView(bytes.buffer);
        const text=p=>String.fromCharCode(...bytes.subarray(p,p+4));
        check(text(0)==='RIFF'&&text(8)==='WAVE','real WAVE header');
        const info={};
        for(let p=12;p+8<=bytes.length;){
          const n=view.getUint32(p+4,true), id=text(p);
          check(p+8+n<=bytes.length,'bounded WAVE chunk');
          if(id==='fmt ') info.channels=view.getUint16(p+10,true);
          if(id==='data'){info.bytes=n;info.hash=bitmapDigest(bytes.subarray(p+8,p+8+n));}
          p+=8+n+(n&1);
        }
        check(info.channels===160&&info.bytes>0,'real wide audio');
        return info;
      };
      const wave=await inspect(out);
      same(wave,await inspect(direct),'same C++ PCM data');
      return {...wave,peakBytes:actualPeaks};
    });

  for(const logical of [false,true]) {
    await probe('windows-audit-physical-channels'+(logical?'-logical':''),['LICE_ScaledBlit'],
      'Copies one channel in physical pixels between bitmaps at 150% scale.',async sdk=>{
        const expected=(await reference('probe-audit-physical-channels'+(logical?'-logical':''))).trim().split(/\s+/).map(Number);
        check(expected.length===2&&expected[1]===36,'native pixel transfer covers the target rectangle');
        const src=await native('LICE_CreateBitmap',1,4,4), dst=await native('LICE_CreateBitmap',1,8,8);
        try {
          await native('method',src,'SetDrawingScale',384);
          await native('method',dst,'SetDrawingScale',384);
          await native('LICE_Clear',src,0xff42301c);
          await native('LICE_Clear',dst,0xff705038);
          const span=logical?4:6, origin=logical?2:5;
          await sdk('LICE_ScaledBlit',dst,src,origin,origin,span,span,0,0,span,span,1,logical?0xf1:0x200f1);
          const pixels=await native('method',dst,'ReadPixels',0,0,12,12);
          const result=[bitmapDigest(pixels),pixels.filter(c=>c!==0xff705038).length];
          same(result,expected,'C++ and bridge write the same physical pixels');
          return {hash:result[0],changed:result[1],scale:384};
        } finally { await native('LICE__Destroy',src); await native('LICE__Destroy',dst); }
      });
  }

  await probe('windows-audit-project-config-registration',['plugin_register'],
    'Confirms a published native project-config callback runs on save and is detached on release.',async(sdk,mode)=>{
      const ref=action=>reference('probe-audit-project-config '+action);
      const count=async()=>Number(await ref('saves'));
      const save=async stage=>{
        const file='sdk-audit-project-cfg-'+mode+'-'+stage+'.rpp';
        await native('Main_SaveProjectEx',0,directory+'/'+file,8);
        const text=await reaper.fs.readText(file);
        check(text.includes('<REAPER_PROJECT'),'host created a real project file');
        return text.includes('REAWEB_AUDIT_PROJECT_CONFIG 731');
      };
      let live, direct=false;
      try {
        check(Number(await ref('add'))>0,'C++ installs a projectconfig callback');
        direct=true;
        const first=await count();
        same(await save('direct'),true,'direct callback writes the project line');
        const delta=await count()-first;
        check(delta>0,'C++ callback ran');
        await ref('remove');
        direct=false;
        same(await save('direct-removed'),false,'native callback is detached');
        same(await ref('publish'),'1','publish the native callback');
        live=await sdk('plugin_register','projectconfig',{nativeProjectConfig:'sdk-audit-config'});
        check(live?.handle,'bridge registered the project callback');
        same(await ref('withdraw'),'0','provider remains pinned');
        const second=await count();
        same(await save('bridge'),true,'bridge callback writes the same project line');
        same(await count()-second,delta,'same number of native callback invocations');
        const status=await sdk('plugin_register','-projectconfig',live);
        live=null;
        same(await save('bridge-removed'),false,'removed callback no longer writes');
        same(await ref('withdraw'),'1','native provider is released');
        return {callbacks:delta,written:true,removed:true,status};
      } finally {
        if(live) await reaper.native.release(live);
        if(direct) await ref('remove');
        await ref('withdraw');
      }
    });

  await probe('windows-audit-builtin-export-invoke',['plugin_getapi'],
    'Invokes a known SDK export without a separate provider and rejects recursive lookup.',async sdk=>{
      const raw=await reference('probe-audit-builtin-export');
      check(/^count=\d+$/.test(raw),'C++ resolves the CountTracks symbol');
      const count=Number(raw.slice(6));
      check(count>0,'isolated project has tracks');
      same(await sdk('plugin_getapi',{name:'CountTracks',mode:'invoke',args:[0]}),count,'same SDK function and result');
      same(await sdk('plugin_getapi',{name:'plugin_getapi',mode:'invoke',args:[]}).then(()=>null,e=>e.code),
        'NATIVE_UNAVAILABLE','lookup cannot recursively invoke itself');
      return {name:'CountTracks',count};
    });

  await probe('windows-audit-color-theme-tail',['GetColorThemeStruct'],
    'Compares 24 named fields against the live structure and legacy color queries.',async sdk=>{
      const [bytes,...raw]=(await reference('probe-audit-tail-colors')).trim().split(/\s+/).map(Number);
      const {out,returnValue:theme}=await sdk('GetColorThemeStruct','fields');
      same(out.szOut,bytes,'native structure size');
      const fields=['offlinetext','seltrack','seltrack2','item_grouphl','main_textshadow','env_mute_track','env_mute_sends',
        'mcp_sends_midihw','tcp_locked_drawmode','tcp_locked_color','selitem_tag','activetake_tag','midifont_col_dark',
        'midifont_col_light','midioct','midioct_inline','midi_selbgcol','midi_selbgmode','arrange_bg','mcp_fxparm_normal',
        'mcp_fxparm_bypassed','mcp_fxparm_offlined','env_item_pitch','main_resize_color'];
      same(raw.length,2*fields.length,'each field has both reference values');
      const verified=fields.filter((key,i)=>{
        const actual=raw[2*i], legacy=raw[2*i+1];
        if(actual===legacy&&legacy!==-2147483648) {
          same(theme[key],actual,'native field '+key);
          return true;
        }
        check(!(key in theme),'omit unconfirmed '+key);
        return false;
      });
      check(verified.length>0,'verified theme fields');
      return {bytes,verified};
    });

  for(const api of ['GetIconThemePointer','GetIconThemePointerForDPI','GetIconThemeStruct']) {
    await probe('windows-audit-icon-background-standalone-'+api,[api],
      'Validates complete pixel copies of independent bitmaps confirmed by the host theme entry.',async sdk=>{
        const original=await native('GetLastColorThemeFile');
        check(await native('OpenColorThemeFile',directory+'/sdk-other.ReaperThemeZip'),'load REAPER 6 theme');
        const scaled=api==='GetIconThemePointerForDPI',structure=api==='GetIconThemeStruct', dpi=scaled?384:0;
        const verified=[],skipped=[];
        try {
          const names=['scrollbar','midi_note_colormap'];
          if(structure) names.push('toolbar_save');
          for(const name of names) {
            const toolbar=name==='toolbar_save';
            const raw=(await reference(toolbar?'probe-audit-icon-theme named-full toolbar_save 256':
              'probe-audit-icon-standalone '+name+' '+dpi)).trim();
            if(!/^\d/.test(raw)) {skipped.push([name,raw]);continue;}
            const values=raw.split(/\s+/).map(Number);
            const [w,h,wanted]=toolbar?[values[2],values[3],values[4]]:values.slice(1);
            const output=await sdk(api,{name,mode:'bitmap'},...(scaled?[dpi]:[]));
            if(structure&&!toolbar) same(output.out.szOut,values[0],'native icon theme size');
            const bitmap=(structure?output.returnValue:output).bitmap;
            const owned={handle:bitmap.handle};
            try {
              let digest=2166136261;
              const chunk=Math.max(1,Math.floor(8192/bitmap.width));
              for(let y=0;y<bitmap.height;y+=chunk)
                for(const pixel of await native('method',owned,'ReadPixels',0,y,bitmap.width,Math.min(chunk,bitmap.height-y)))
                  digest=Math.imul(digest^pixel,16777619)>>>0;
              same([bitmap.width,bitmap.height,digest],[w,h,wanted],'native bitmap pixels');
              verified.push({name,w,h,digest});
            } finally { await reaper.native.release(owned); }
          }
        } finally { await native('OpenColorThemeFile',original||directory+'/sdk-default.ReaperThemeZip'); }
        check(verified.length>0,JSON.stringify(skipped));
        return {verified,skipped,dpi};
      });
  }

  await probe('windows-audit-osc-zero-tail',['SendLocalOscMessage'],
    'Checks a complete OSC message with one trailing zero word.',async sdk=>{
      const ref=command=>reference('probe-osc-lifetime '+command);
      const packet=[47,112,108,97,121,0,0,0,44,102,0,0,63,128,0,0,0,0,0,0];
      const playing=async()=>Boolean((await native('GetPlayState'))&1);
      const handler=await native('CreateLocalOscHandler',null,'queue');
      try {
        check((await ref('open')).startsWith('1 '),'native OSC handler');
        await native('OnStopButton');
        same(Number(await ref('zero-tail')),packet.length,'native packet extent');
        await until(playing,Boolean,'C++ playback from padded packet',12);
        await native('OnStopButton');
        await sdk('SendLocalOscMessage',handler,packet,packet.length);
        await until(playing,Boolean,'bridge playback from padded packet',12);

        return {bytes:packet.length,playing:true};
      } finally { await ref('close'); await native('OnStopButton'); await native('DestroyLocalOscHandler',handler); }
    });
  for(const [kind,api] of [['polygon','LICE_FillConvexPolygon'],['line','LICE_ThickFLine'],['blit','LICE_ScaledBlit'],
    ['background','WDL_VirtualWnd_ScaledBlitBG']]) {
    await probe('windows-audit-extended-drawing-'+kind,[api],
      'Compares the newly accepted SDK drawing geometry or empty bitmap descriptor.',async sdk=>{
        const expected=(await reference('probe-audit-extended-drawing '+kind)).trim().split(/\s+/).map(Number);
        const src=await native('LICE_CreateBitmap',0,4,4), dst=await native('LICE_CreateBitmap',0,12,8);
        try {
          await native('LICE_Clear',src,0xff42301c);
          await native('LICE_Clear',dst,0xff705038);
          if(kind==='polygon') {
            const x=[-20000000,-20000000,20000000,20000000], y=[-20000000,4,-20000000,4];
            await sdk(api,dst,[...x,...x],[...y,...y],8,0xff42301c,1,0);
          } else if(kind==='line') await sdk(api,dst,3,'2e19',5,'2e19',0xff42301c,1,0,1);
          else if(kind==='blit') await sdk(api,dst,src,2,1,80000000,4,1,1,1,1,1,0);
          else same(await sdk(api,dst,{bitmap:null,margins:[2,0,2,2]},1,1,10,6,1,1,9,5,1,0),false,'bridge reports an empty background');
          const pixels=await native('method',dst,'ReadPixels',0,0,12,8);
          const actual=[bitmapDigest(pixels),pixels[3*12+5]];
          same(actual,expected,'same SDK pixel data');
          if(kind==='blit'||kind==='polygon') check(pixels.includes(0xff42301c)&&pixels.includes(0xff705038),'visible clipped fill');
          else check(pixels.every(pixel=>pixel===0xff705038),'no writes');
          return {digest:actual[0],center:actual[1]};
        } finally { await native('LICE__Destroy',src); await native('LICE__Destroy',dst); }
      });
  }

  await probe('windows-audit-theme-deprecated-fields',['GetColorThemeStruct'],
    'Checks named legacy colors against native structure storage and host color indices.',async sdk=>{
      const [bytes,...raw]=(await reference('probe-audit-deprecated-colors')).trim().split(/\s+/).map(Number);
      const {out,returnValue:theme}=await sdk('GetColorThemeStruct','fields');
      same(out.szOut,bytes,'native structure size');
      const fields=[['DEPRECATED_trackbgsel',2],['DEPRECATED_peaksel',2],['DEPRECATED_peaksedgecolor',1],
        ['DEPRECATED_fader_tint',2],['DEPRECATED_itembgselcolor2',1],['DEPRECATED_peaksedgecolor2',1]];
      const verified=[];
      let index=0;
      for(const [name,count] of fields) {
        const values=Array.from({length:count},(_,n)=>raw[index+2*n]);
        if(values.every((value,n)=>value!==-2147483648&&value===raw[index+2*n+1])) {
          same(theme[name],count===1?values[0]:values,'native field '+name);
          verified.push(name);
        } else check(!(name in theme),'omit unconfirmed fields');
        index+=count*2;
      }
      check(verified.length>0,'at least one verified legacy field');
      return {bytes,verified};
    });

  for(const channels of [160,512]) {
    await probe('windows-audit-sink-'+channels,['PCM_Sink_CreateEx'],
      'Compares a WAVE sink above 128 channels, including channel count and frame bytes.',async (sdk,mode)=>{
        const frames=8;
        same(Number(await reference('probe-audit-sink-'+channels)),channels,'C++ sink channel count');
        const file='sdk-bridge-'+channels+'-'+mode+'.wav';
        const sink=await sdk('PCM_Sink_CreateEx',0,directory+'/'+file,[101,118,97,119],4,channels,48000,false);
        check(sink?.handle,'WAVE sink created');
        try {
          same(await native('method',sink,'GetNumChannels'),channels,'same SDK channel count');
          const planes=Array.from({length:channels},(_,i)=>Array(frames).fill((i+1)/(channels===160?256:1024)));
          await resourceMethod(mode,sink,'WriteDoubles',planes,frames,channels,0,1);
        } finally { await reaper.native.release(sink); }
        const inspect=async name=>{
          const bytes=Uint8Array.from(await reaper.fs.readBinary(name));
          const view=new DataView(bytes.buffer);
          const code=offset=>String.fromCharCode(...bytes.subarray(offset,offset+4));
          check(code(0)==='RIFF'&&code(8)==='WAVE','real WAVE file');
          const result={};
          for(let offset=12; offset+8<=bytes.length;) {
            const size=view.getUint32(offset+4,true), tag=code(offset);
            check(offset+8+size<=bytes.length,'bounded WAVE chunks');
            if(tag==='fmt ') {result.channels=view.getUint16(offset+10,true);result.rate=view.getUint32(offset+12,true);}
            if(tag==='data') {
              result.bytes=size;
              result.digest=bytes.subarray(offset+8,offset+8+size).reduce((h,b)=>Math.imul(h^b,16777619)>>>0,2166136261);
            }
            offset+=8+size+(size&1);
          }
          check(result.channels===channels&&result.rate===48000&&result.bytes>0,'actual wide WAVE content');
          return result;
        };
        const actual=await inspect(file);
        same(actual,await inspect('sdk-direct-'+channels+'.wav'),'native file layout and sample bytes');
        return actual;
      });
  }

  for(const [kind,api] of [['polygon','LICE_FillConvexPolygon'],['line','LICE_ThickFLine'],['blit','LICE_ScaledBlit'],
    ['background','WDL_VirtualWnd_ScaledBlitBG']]) {
    await probe('windows-audit-distant-drawing-'+kind,[api],
      'Compares disjoint drawing and the zero-margin background mode with C++.',async sdk=>{
        const expected=(await reference('probe-audit-distant-drawing '+kind)).trim().split(/\s+/).map(Number);
        const src=await native('LICE_CreateBitmap',0,4,4), dst=await native('LICE_CreateBitmap',0,12,8);
        try {
          await native('LICE_Clear',src,0xff42301c);
          await native('LICE_Clear',dst,0xff705038);
          if(kind==='polygon') await sdk(api,dst,[600000000,600000004,600000008],[1,1,6],3,0xff42301c,1,0);
          else if(kind==='line') {
            await sdk(api,dst,'2e19',3,'2e19',5,0xff42301c,1,0,1);
            same(await sdk(api,dst,'2e999',3,'2e19',5,0xff42301c,1,0,1).then(()=>null,e=>e.code),
              'INVALID_ARGUMENT','non-finite coordinate text rejected');
          }
          else if(kind==='blit') await sdk(api,dst,src,600000000,1,10,6,.25,.25,3.5,3.5,1,0);
          else await sdk(api,dst,{bitmap:src,margins:[2,0,2,2],outside:[0,0,0,0]},1,1,10,6,1,1,9,5,1,0);
          const pixels=await native('method',dst,'ReadPixels',0,0,12,8);
          const actual=[bitmapDigest(pixels),pixels[3*12+5]];
          same(actual,expected,'same SDK pixel data');
          if(kind==='background') check(pixels.includes(0xff42301c)&&pixels.includes(0xff705038),'native clipped fill');
          else check(pixels.every(pixel=>pixel===0xff705038),'no writes for disjoint geometry');
          return {digest:actual[0],center:actual[1]};
        } finally { await native('LICE__Destroy',src); await native('LICE__Destroy',dst); }
      });
  }

  await probe('windows-audit-theme-transport-font',['GetColorThemeStruct'],
    'Compares the transport status font with the native LOGFONT snapshot.',async sdk=>{
      const [bytes,...expected]=(await reference('probe-audit-transport-font')).trim().split(/\s+/).map(Number);
      const {out,returnValue}=await sdk('GetColorThemeStruct','fonts');
      const font=returnValue.fonts.transport;
      const fields=['height','width','escapement','orientation','weight','italic','underline','strikeOut','charSet',
        'outPrecision','clipPrecision','quality','pitchAndFamily'];
      check(font&&expected.length>=fields.length,'transport LOGFONT present');
      same([out.szOut,...fields.map(key=>font[key])],[bytes,...expected.slice(0,fields.length)],'native font metrics');
      if(expected.slice(fields.length).every(byte=>byte<128))
        same(font.face,String.fromCharCode(...expected.slice(fields.length)),'same ASCII face');
      return {bytes,face:font.face,height:font.height,weight:font.weight};
    });

  await probe('windows-audit-front-command-hook2',['plugin_register'],
    'Compares native and bridge front-of-list hookcommand2 dispatch and cleanup.',async sdk=>{
      const ref=step=>reference('probe-audit-front-hook2 '+step);
      let hook;
      try {
        check(Number(await ref('base'))>0,'native consuming hook');
        same(await ref('invoke'),'T','native action dispatch');
        check(Number(await ref('front'))>0,'C++ accepts the front registration');
        same(await ref('invoke'),'FT','native front then tail');
        const removed=Number(await ref('drop-front'));
        same(await ref('publish'),'1','published native callback');
        hook=await sdk('plugin_register','<hookcommand2',{nativeActionHook2:'sdk-audit-front2'});
        check(hook?.handle,'document-owned registration');
        same(await ref('invoke'),'FT','equivalent action order');
        same(await sdk('plugin_register','-hookcommand2',hook),removed,'equivalent unsubscribe status');
        hook=null;
        same(await ref('invoke'),'T','no callback after removal');
        return {order:'FT',removed};
      } finally {
        if(hook) await reaper.native.release(hook);
        await ref('drop-front'); await ref('withdraw'); await ref('drop-base');
      }
    });

  await probe('windows-audit-osc-utf8-string',['SendLocalOscMessage'],
    'Preserves the UTF-8 wire bytes, including embedded NUL delimiters, in a string packet.',async sdk=>{
      const ref=step=>reference('probe-osc-lifetime '+step);
      const playing=async()=>Boolean((await native('GetPlayState'))&1);
      const packet='/play\x00\x00\x00SDK \u6d4b\u8bd5';
      const length=8, byteLength=new TextEncoder().encode(packet).length;
      const handler=await native('CreateLocalOscHandler',null,'queue');
      try {
        check((await ref('open')).startsWith('1 '),'native OSC handler');
        await native('OnStopButton');
        same(Number(await ref('address-only')),length,'same wire extent');
        await until(playing,Boolean,'C++ dispatches the packet prefix');
        await native('OnStopButton');
        same(await sdk('SendLocalOscMessage',handler,packet,byteLength+1).then(()=>null,e=>e.code),
          'INVALID_ARGUMENT','an out-of-bounds byte extent is rejected');
        check(!await playing(),'invalid extent did not dispatch');
        await sdk('SendLocalOscMessage',handler,packet,length);
        check(await until(playing,Boolean,'bridge dispatches only the specified bytes'),'playback started');
        return {bytes:length,utf8BufferBytes:byteLength,characters:packet.length,playing:true};
      } finally { await ref('close'); await native('OnStopButton'); await native('DestroyLocalOscHandler',handler); }
    });

  for(const [kind,api] of [['polygon','LICE_FillConvexPolygon'],['line','LICE_ThickFLine'],['blit','LICE_ScaledBlit'],
    ['background','WDL_VirtualWnd_ScaledBlitBG']]) {
    await probe('windows-audit-signed-drawing-'+kind,[api],
      'Compares additive blending with negative and greater-than-one alpha in C++.',async sdk=>{
        const expected=(await reference('probe-audit-signed-drawing '+kind)).trim().split(/\s+/).map(Number);
        const src=await native('LICE_CreateBitmap',0,4,4), dest=await native('LICE_CreateBitmap',0,12,8);
        try {
          await native('LICE_Clear',src,0xff42301c);
          const actual=[];
          for(const alpha of [-.5,1.5]) {
            await native('LICE_Clear',dest,0xff705038);
            if(kind==='polygon') await sdk(api,dest,[1,9,6],[1,1,6],3,0xff42301c,alpha,1);
            else if(kind==='line') await sdk(api,dest,2,3,9,3,0xff42301c,alpha,1,3);
            else if(kind==='blit') await sdk(api,dest,src,1,1,10,6,.25,.25,3.5,3.5,alpha,1);
            else await sdk(api,dest,src,1,1,10,6,0,0,12,8,alpha,1);
            const pixels=await native('method',dest,'ReadPixels',0,0,12,8);
            actual.push(bitmapDigest(pixels),pixels[3*12+5]);
          }
          same(actual,expected,'same SDK raster and center pixels');
          check(expected[1]!==expected[3]&&(expected[1]!==0xff705038||expected[3]!==0xff705038),'native blend effects');
          return {alpha:[-.5,1.5],hashes:[actual[0],actual[2]],pixels:[actual[1],actual[3]]};
        } finally { await native('LICE__Destroy',src); await native('LICE__Destroy',dest); }
      });
  }

  await probe('windows-audit-project-render-settings',['projectconfig_var_addr'],
    'Compares writes at the rendering offsets with real REAPER render settings.',async sdk=>{
      const ref=async step=>(await reference('probe-audit-project-render '+step)).trim().split(/\s+/).map(Number);
      const original=await ref('save');
      const values=[96000,6,5];
      try {
        const expected=await ref('apply');
        same(expected.length,9,'verified project offsets');
        same([expected[2],expected[5],expected[8]],values,'SDK render settings changed');
        same(await ref('restore'),original,'original render settings restored');
        const stored=[expected.slice(0,3),expected.slice(3,6),expected.slice(6,9)];
        for(let i=0;i<values.length;i++) {
          const pair=stored.find(row=>row[1]===values[i]);
          check(pair,'SDK getter matches a stored render field');
          same(await sdk('projectconfig_var_addr',0,{offset:pair[0],value:values[i]}),values[i],'live native storage');
        }
        same(await ref('read'),expected,'same native storage and render settings');
        return {rate:values[0],channels:values[1],dither:values[2],stored};
      } finally { await ref('restore'); }
    });

  await probe('windows-audit-theme-list-fields',['GetColorThemeStruct'],
    'Compares list-view colors and zoom marquee mode against the native structure.',async sdk=>{
      const [bytes,...raw]=(await reference('probe-audit-color-list')).trim().split(/\s+/).map(Number);
      const expected=raw.filter((value,index)=>index%2===0);
      same(expected.length,8,'native scalar values');
      same(expected,raw.filter((value,index)=>index%2===1),'verified legacy color indices');
      const {returnValue:theme,out}=await sdk('GetColorThemeStruct','fields');
      same(out.szOut,bytes,'native size');
      same([theme.marqueezoom_drawmode,theme.genlist_bg,theme.genlist_fg,theme.genlist_gridlines,
        ...theme.genlist_sel,...theme.genlist_selinactive],expected,'native values');
      return {fields:expected.length,bytes};
    });

  await probe('windows-audit-owned-utf8-export',['plugin_register'],
    'Registers an exact UTF-8 export name through the bridge and calls it from C++.',async sdk=>{
      const ref=step=>reference('probe-audit-utf8-api '+step);
      const name='ReaWebAudit \u6d4b\u8bd5', provider='sdk-audit-callable';
      const present=()=>native('plugin_getapi',{name,mode:'present'});
      let token;
      try {
        same(await ref('publish'),'1','valid native provider');
        same(await present(),false,'symbol unused');
        token=await sdk('plugin_register','API_'+name,{nativeApi:provider});
        check(token?.handle,'owned registration');
        same(await ref('direct'),'42','the SDK resolves and calls the exact name');
        same(await ref('withdraw'),'0','registration retains its provider');
        await sdk('plugin_register','-API_'+name,token);
        token=null;
        same(await present(),false,'explicit unregister removed the native export');
        same(await ref('withdraw'),'1','unregistration releases the provider');
        return {nativeValue:42,removed:true};
      } finally { if(token) await reaper.native.release(token); await ref('withdraw'); }
    });

  await probe('windows-audit-osc-padded-fields',['SendLocalOscMessage'],
    'Compares host playback dispatch with bytes in OSC padding.',async sdk=>{
      const ref=step=>reference('probe-osc-lifetime '+step);
      const packet=[47,112,108,97,121,0,17,23,44,102,0,29,63,128,0,0];
      const playing=async()=>Boolean((await native('GetPlayState'))&1);
      const handler=await native('CreateLocalOscHandler',null,'queue');
      try {
        check((await ref('open')).startsWith('1 '),'native OSC handler');
        await native('OnStopButton');
        same(Number(await ref('padded')),packet.length,'same wire extent');
        check(await until(playing,Boolean,'C++ padded playback control',12),'host accepts the padded message');
        await native('OnStopButton');
        await sdk('SendLocalOscMessage',handler,packet,packet.length);
        check(await until(playing,Boolean,'bridge padded playback control',12),'bridge reaches the same action');
        return {bytes:packet.length,playing:true};
      } finally { await ref('close'); await native('OnStopButton'); await native('DestroyLocalOscHandler',handler); }
    });

  await probe('windows-audit-native-tempo-midi-preview',['PlayTrackPreview2Ex'],
    'Compares MIDI preview timing without a fixed tempo override and after removal of the original take.',async sdk=>{
      const observe=step=>reference('probe-midi-preview '+step);
      const record=async()=>{
        const values=(await reaper.fs.readText('sdk-midi-preview.txt').catch(()=>'')).trim().split(/\s+/).map(Number);
        const events=[];
        for(let i=2;i+3<values.length;i+=4) events.push(values.slice(i,i+4));
        return {blocks:values[0],rate:values[1],events};
      };
      const notes=async before=>{
        const row=await record();
        const on=row.events.slice(before.events.length).filter(([,kind,,velocity])=>(kind&240)===144&&velocity>0);
        const first=on.find(event=>event[2]===60), second=on.find(event=>event[2]===62);
        return first&&second?(second[0]-first[0])/row.rate:0;
      };
      const sourceItem=await native('CreateNewMIDIItemInProj',target,0,2,false);
      const sourceTake=await native('GetActiveTake',sourceItem);
      const source=await native('GetMediaItemTake_Source',sourceTake);
      const tempo=await native('Master_GetTempo');
      let preview,deleted=false;
      try {
        await native('SetCurrentBPM',0,90,false);
        for(const [start,key] of [[120,60],[1080,62]])
          check(await native('MIDI_InsertNote',sourceTake,false,false,start,start+120,0,key,100,false),'MIDI note inserted');
        const before=await until(record,row=>row.blocks>4&&row.rate>0,'MIDI monitor is processing FX blocks',90);
        const status=Number((await observe('start-native')).split(' ')[0]);
        check(status>0,'C++ starts the MIDI source');
        const direct=await until(()=>notes(before),n=>n>0,'C++ MIDI note interval',90);
        check(Number(await observe('stop'))>0,'C++ stop');
        const start=await record();
        const result=await sdk('PlayTrackPreview2Ex',0,{source,track:target,loop:true},0,0);
        same(result.returnValue,status,'same start status');
        preview=result.out.preview;
        deleted=await native('DeleteTrackMediaItem',target,sourceItem);
        check(deleted,'original take removed');
        const bridge=await until(()=>notes(start),n=>n>0,'bridge MIDI notes after deletion',90);
        near(bridge,direct,'same note interval',.025);
        return {direct,bridge,deleted};
      } finally {
        if(preview) await reaper.native.release(preview);
        await observe('stop');
        if(!deleted) await native('DeleteTrackMediaItem',target,sourceItem);
        await native('SetCurrentBPM',0,tempo,false);
      }
    });

  await probe('windows-audit-project-rate-grid',['projectconfig_var_addr'],
    'Checks thirteen typed project offsets and SDK updates to rate activation and grid swing.',async sdk=>{
      const ref=async action=>(await reference('probe-audit-project-rate-grid '+action)).trim().split(/\s+/).map(Number);
      const project=0, read=offset=>sdk('projectconfig_var_addr',project,offset);
      const write=(offset,value)=>sdk('projectconfig_var_addr',project,{offset,value});
      try {
        await ref('setup');
        const expected=await ref('apply');
        same(expected.length,30,'thirteen native offset/value pairs');
        same([expected[0],expected[2],expected[3]],[1,1,-.375],'native project settings changed');
        const rate=expected[4],swing=expected[6];
        await ref('reset');
        same(await write(rate,1),expected[5],'raw rate-enable value');
        same(await write(swing,-.375),expected[7],'raw swing value');
        same(await ref('read'),expected,'same live project settings and typed storage');
        for(let index=4;index<expected.length;index+=2)
          same(await read(expected[index]),expected[index+1],'native value at '+expected[index]);
        return {fields:13,rateEnabled:expected[0],swing:expected[3]};
      } finally { await ref('restore'); }
    });

  for(const [kind,api] of [['polygon','LICE_FillConvexPolygon'],['line','LICE_ThickFLine'],['blit','LICE_ScaledBlit'],
    ['background','WDL_VirtualWnd_ScaledBlitBG']]) {
    await probe('windows-audit-null-drawing-'+kind,[api],
      'Compares the native null bitmap or null background behavior.',async sdk=>{
        const expected=Number(await reference('probe-audit-null-drawing '+kind));
        const bitmap=await native('LICE_CreateBitmap',0,8,6);
        try {
          await native('LICE_Clear',bitmap,0xff102030);
          let result=null;
          if(kind==='polygon') result=await sdk(api,null,[1,6,4],[0,2,5],3,0xff440022,1,0);
          else if(kind==='line') result=await sdk(api,null,1,1,6,4,0xff440022,1,0,3);
          else if(kind==='blit') {
            same(await sdk(api,null,bitmap,0,0,8,6,0,0,2,2,1,0),null,'null destination');
            result=await sdk(api,bitmap,null,0,0,8,6,0,0,2,2,1,0);
          } else result=await sdk(api,bitmap,null,0,0,8,6,0,0,8,6,1,0);
          const pixels=await native('method',bitmap,'ReadPixels',0,0,8,6), digest=bitmapDigest(pixels);
          same(digest,expected,'same untouched pixels as C++');
          same(result,kind==='background'?false:null,'bridge no-op result');
          check(pixels.every(pixel=>pixel===0xff102030),'destination remains unchanged');
          return {result,digest};
        } finally { await native('LICE__Destroy',bitmap); }
      });
  }

  for(const api of ['GetIconThemePointer','GetIconThemePointerForDPI','GetIconThemeStruct']) for(const variant of ['','envelope-','detail-','panels-','inline-','transport-']) {
    await probe('windows-audit-icon-background-'+variant+api,[api],
      'Compares live theme background margins, alpha flags and copied pixels.',async sdk=>{
        if(!(await reaper.fs.stat('sdk-other.ReaperThemeZip')).exists) blocked('The REAPER 6 theme fixture is unavailable.');
        const original=await native('GetLastColorThemeFile');
        check(await native('OpenColorThemeFile',directory+'/sdk-other.ReaperThemeZip'),'load REAPER 6 background images');
        const scaled=api==='GetIconThemePointerForDPI', structure=api==='GetIconThemeStruct';
        const dpi=scaled?384:0, verified=[], skipped=[];
        const names=variant==='transport-'?['transport_bpm_bg','transport_group_bg']:
          variant==='inline-'?['midi_inline_close','midi_inline_scroll','midi_inline_scrollbar','midi_inline_scrollthumb']:
          variant==='panels-'?['tcp_fxparm_bg','mcp_fxparm_bg','tcp_fxparm_norm','mcp_sendlist_bg',
          'mcp_fxlist_bg','mcp_master_fxlist_bg','mcp_fxlist_norm','mcp_sendlist_norm']:
          variant==='detail-'?['tcp_namebg','mcp_namebg','item_bg','folder_start','folder_indent','folder_end',
          'piano_white_key','piano_black_key']:
          variant==='envelope-'?['envcp_bg','envcp_bgsel','envcp_namebg']:['transport_bg','tcp_bg','tcp_bgsel','mcp_bg','mcp_bgsel'];
        try { for(const name of names) {
          const bitmapOnly=name==='midi_inline_close'||name==='midi_inline_scroll';
          const raw=(await reference((bitmapOnly?'probe-audit-icon-standalone ':'probe-audit-icon-background ')+name+' '+dpi)).trim();
          if(!/^\d/.test(raw)) { skipped.push([name,raw]); continue; }
          const expected=raw.split(/\s+/).map(Number);
          same(expected.length,bitmapOnly?4:13,'native theme description');
          const query=bitmapOnly?{name,mode:'bitmap'}:structure?{background:name}:{name,mode:'background'};
          const result=await sdk(api,query,...(scaled?[dpi]:[]));
          const bg=structure?result.returnValue:result;
          if(structure) same(result.out.szOut,expected[0],'native structure size');
          const bitmap=bg.bitmap, owned={handle:bitmap.handle};
          try {
            let digest=2166136261;
            const step=Math.max(1,Math.floor(8192/bitmap.width));
            for(let y=0;y<bitmap.height;y+=step)
              for(const pixel of await native('method',owned,'ReadPixels',0,y,bitmap.width,Math.min(step,bitmap.height-y)))
                digest=Math.imul(digest^pixel,16777619)>>>0;
            const actual=[bitmap.width,bitmap.height,digest];
            if(!bitmapOnly) actual.push(...bg.margins,...bg.outside,bg.alphaFlags);
            same(actual,expected.slice(1),'same SDK image');
            verified.push({name,width:bitmap.width,height:bitmap.height,digest});
          } finally { await reaper.native.release(owned); }
        } } finally { await native('OpenColorThemeFile',original||directory+'/sdk-default.ReaperThemeZip'); }
        check(verified.length>0,JSON.stringify(skipped));
        return {dpi,verified,skipped};
      });
  }

  await probe('windows-audit-theme-transport-fields',['GetColorThemeStruct'],
    'Compares the theme colors after the native transport font.',async sdk=>{
      const [bytes,...raw]=(await reference('probe-audit-color-transport')).trim().split(/\s+/).map(Number);
      const expected=raw.filter((value,index)=>index%2===0);
      same(expected.length,16,'native transport color prefix');
      same(expected,raw.filter((value,index)=>index%2===1),'legacy color indices confirm the raw structure');
      const result=await sdk('GetColorThemeStruct','fields'), value=result.returnValue;
      same(result.out.szOut,bytes,'native structure extent');
      same([value.transport_status_font_color,value.transport_status_bg_color,value.transport_editbk,value.main_bg2,value.main_text2,
        value.toolbar_button_text_on,value.toolbar_frame,...value.vu_ind,value.io_text,...value.io_3d,
        value.marqueezoom_fill,value.marqueezoom_outline],expected,'C++ field values');
      return {fields:expected.length,bytes};
    });

  await probe('windows-audit-front-command-hook',['plugin_register'],
    'Checks SDK front-of-queue registration and cleanup against a consuming native hook.',async sdk=>{
      const ref=action=>reference('probe-audit-front-hook '+action);
      const trigger=async()=>{
        await ref('clear');
        await native('Main_OnCommand',40042,0);
        return await ref('order');
      };
      let hook;
      try {
        check(Number(await ref('base'))>0,'native consuming hook');
        same(await trigger(),'N','baseline native dispatch');
        check(Number(await ref('front'))>0,'C++ front hook registration');
        const expected=await trigger();
        same(expected,'FN','front hook precedes the consuming hook');
        const removed=Number(await ref('drop-front'));
        same(await ref('publish'),'1','published callback');
        hook=await sdk('plugin_register','<hookcommand',{nativeActionHook:'sdk-audit-front'});
        check(hook?.handle,'SDK returned a managed registration');
        same(await trigger(),expected,'equivalent callback order');
        same(await sdk('plugin_register','-hookcommand',hook),removed,'SDK unregistration status');
        hook=null;
        same(await trigger(),'N','only native consuming hook remains');
        return {expected,removed};
      } finally {
        if(hook) await reaper.native.release(hook);
        await ref('drop-front'); await ref('withdraw'); await ref('drop-base');
      }
    });

  const hashBytes=bytes=>{
    let hash=2166136261;
    for (const byte of bytes) hash=Math.imul(hash^byte,16777619);
    return hash>>>0;
  };

  for(const [kind,api] of [['blit','LICE_ScaledBlit'],['line','LICE_ThickFLine']]) {
    await probe('windows-audit-zero-opacity-'+kind,[api],
      'Confirms the SDK no-op before the drawing work is bounded.',async sdk=>{
        const expected=(await reference('probe-audit-zero-opacity '+kind)).trim().split(/\s+/).map(Number);
        const line=kind==='line', width=line?4096:32, height=line?3072:4;
        const bitmap=await native('LICE_CreateBitmap',0,width,height);
        check(bitmap?.handle,'bitmap allocated');
        try {
          await native('LICE_Clear',bitmap,0xff102030);
          if(line) await sdk(api,bitmap,2,height/2,width-3,height/2,0xffdc9118,.001,1,100000);
          else await sdk(api,bitmap,bitmap,0,0,2147483647,4,0,0,31,4,0,0);
          const actual=[];
          for(const x of [0,width/2,width-1]) for(const y of [0,height/2,height-1])
            actual.push((await native('method',bitmap,'ReadPixels',x,y,1,1))[0]);
          check(expected.length===9&&expected.every(pixel=>pixel===0xff102030),'C++ kept every point');
          same(actual,expected,'same destination pixels');
          return {untouched:actual.length};
        } finally { await native('LICE__Destroy',bitmap); }
      });
  }

  await probe('windows-audit-background-alpha-precedence',['WDL_VirtualWnd_ScaledBlitBG'],
    'Compares the SDK precedence when both background alpha flags are set.',async sdk=>{
      const expected=(await reference('probe-audit-background-alpha-precedence')).trim().split(/\s+/).map(Number);
      const src=await native('LICE_CreateBitmap',0,16,10);
      const dst=await native('LICE_CreateBitmap',0,12,8);
      try {
        await native('LICE_Clear',src,0x80112233);
        const actual=[];
        for(const [alphaFlags,mode] of [[0x00200020,0x10000],[0x00200020,0],[0x00000020,0x10000]]) {
          await native('LICE_Clear',dst,0xff102030);
          await sdk('WDL_VirtualWnd_ScaledBlitBG',dst,{bitmap:src,margins:[3,3,3,3],alphaFlags},
            0,0,12,8,0,0,12,8,1,mode);
          const pixels=await native('method',dst,'ReadPixels',0,0,12,8);
          actual.push(bitmapDigest(pixels),pixels[4*12+5]);
        }
        check(expected.length===6&&expected[1]===0xff102030&&expected[5]!==expected[1],'SDK exercised both precedence paths');
        same(actual,expected,'same SDK raster and center pixel');
        return {actual};
      } finally {
        await native('LICE__Destroy',src);
        await native('LICE__Destroy',dst);
      }
    });

  await probe('windows-audit-polygon-negative-clipped',['LICE_FillConvexPolygon'],
    'Compares a negative physical start row with safely bounded fixed-point edge advances.',async sdk=>{
      const expected=Number(await reference('probe-audit-drawing-scale polygon-negative-clipped'));
      const dst=await native('LICE_CreateBitmap',1,12,8);
      try {
        same(await native('method',dst,'SetDrawingScale',384),384,'scaled destination');
        await native('LICE_Clear',dst,0xff102030);
        await sdk('LICE_FillConvexPolygon',dst,[-10000,2,8],[-9000000,4,6],3,0xffdc9118,1,0);
        const pixels=await native('method',dst,'ReadPixels',0,0,18,12);
        check(pixels.includes(0xffdc9118)&&pixels.includes(0xff102030),'visible fill and untouched pixels');
        same(bitmapDigest(pixels),expected,'native clipped raster');
        return {digest:expected};
      } finally { await native('LICE__Destroy',dst); }
    });

  await probe('windows-audit-background-half-source',['WDL_VirtualWnd_ScaledBlitBG'],
    'Uses the physical source extent when the source is drawn at half scale.',async sdk=>{
      const expected=Number(await reference('probe-audit-physical-wide background-half'));
      const src=await native('LICE_CreateBitmap',1,40128,8);
      const dst=await native('LICE_CreateBitmap',1,32,4);
      try {
        same(await native('method',src,'SetDrawingScale',128),128,'half-size source');
        same(await native('method',dst,'SetDrawingScale',384),384,'destination drawing scale');
        same(await native('method',dst,'SetAdvisoryScaling',1024),1024,'margin scale');
        await native('LICE_Clear',src,0xff336699);
        await native('LICE_Clear',dst,0xff102030);
        await sdk('WDL_VirtualWnd_ScaledBlitBG',dst,{bitmap:src,margins:[3,1,3,1],outside:[2,1,2,1]},
          0,1,32,2,0,1,32,2,1,0);
        const pixels=await native('method',dst,'ReadPixels',0,0,48,6);
        same(bitmapDigest(pixels),expected,'native raster');
        check(pixels.includes(0xff336699)&&pixels.includes(0xff102030),'real partially clipped fill');
        return {digest:expected};
      } finally {
        await native('LICE__Destroy',src);
        await native('LICE__Destroy',dst);
      }
    });

  for(const [kind,api] of [['blit-reverse-right','LICE_ScaledBlit'],['polygon-wide-slope','LICE_FillConvexPolygon']]) {
    await probe('windows-audit-'+kind,[api],
      'Compares pixels for newly supported clipped geometry.',async sdk=>{
        const polygon=kind==='polygon-wide-slope';
        const expected=Number(await reference(polygon?'probe-audit-drawing-scale '+kind:'probe-audit-physical-wide '+kind));
        const dst=await native('LICE_CreateBitmap',1,polygon?12:32,polygon?8:4);
        let src;
        try {
          same(await native('method',dst,'SetDrawingScale',384),384,'destination drawing scale');
          await native('LICE_Clear',dst,0xff102030);
          if(polygon) await sdk(api,dst,[-20000000,20000000,6],[1,1,6],3,0xffdc9118,1,0);
          else {
            src=await native('LICE_CreateBitmap',1,27000,4);
            same(await native('method',src,'SetDrawingScale',384),384,'source drawing scale');
            await native('LICE_Clear',src,0xff336699);
            await native('method',src,'WritePixels',40450,0,50,6,Array(300).fill(0xff993366));
            await sdk(api,dst,src,0,0,32,4,27030,0,-80,4,1,0);
          }
          const pixels=await native('method',dst,'ReadPixels',0,0,polygon?18:48,polygon?12:6);
          same(bitmapDigest(pixels),expected,'C++ raster');
          check(pixels.includes(0xff102030)&&pixels.some(pixel=>pixel!==0xff102030),'drawn and clipped pixels');
          return {digest:expected,changed:pixels.filter(pixel=>pixel!==0xff102030).length};
        } finally {
          if(src) await native('LICE__Destroy',src);
          await native('LICE__Destroy',dst);
        }
      });
  }

  await probe('windows-audit-thick-line-saturated',['LICE_ThickFLine'],
    'Compares an oversized, partially transparent stroke with native rasterization.',async sdk=>{
      const expected=Number(await reference('probe-audit-physical-wide line-saturated'));
      const dst=await native('LICE_CreateBitmap',1,32,4);
      try {
        same(await native('method',dst,'SetDrawingScale',384),384,'physical scale');
        await native('LICE_Clear',dst,0xff102030);
        await sdk('LICE_ThickFLine',dst,1,1,30,2,0xffdc9118,.5,0,500000);
        const pixels=await native('method',dst,'ReadPixels',0,0,48,6);
        same(bitmapDigest(pixels),expected,'native coverage and blending');
        check(new Set(pixels).size>1,'stroke blends with visible background');
        return {width:500000,digest:expected};
      } finally { await native('LICE__Destroy',dst); }
    });

  for(const [kind,api] of [['blit-point','LICE_ScaledBlit'],['line-offscreen','LICE_ThickFLine'],
    ['polygon-wide-rect','LICE_FillConvexPolygon']]) {
    await probe('windows-audit-'+kind,[api],
      'Compares a previously rejected geometry with native drawing.',async sdk=>{
        const polygon=kind==='polygon-wide-rect', line=kind==='line-offscreen';
        const expected=Number(await reference(polygon?'probe-audit-drawing-scale '+kind:'probe-audit-physical-wide '+kind));
        const dst=await native('LICE_CreateBitmap',1,polygon?12:32,polygon?8:4);
        let src;
        try {
          same(await native('method',dst,'SetDrawingScale',384),384,'physical scale');
          await native('LICE_Clear',dst,0xff102030);
          if(polygon) {
            await sdk(api,dst,[-20000000,20000000,20000000,-20000000],[2,2,6,6],4,0xffdc9118,1,0);
          } else if(line) {
            await sdk(api,dst,-200,1,-300,2,0xffdc9118,1,0,2147483647);
          } else {
            src=await native('LICE_CreateBitmap',1,27000,4);
            same(await native('method',src,'SetDrawingScale',384),384,'scaled source');
            await native('LICE_Clear',src,0xff336699);
            await native('method',src,'WritePixels',40450,0,50,6,Array(300).fill(0xff993366));
            await sdk(api,dst,src,0,0,32,4,26990.5,0,0,4,1,0);
          }
          const pixels=await native('method',dst,'ReadPixels',0,0,polygon?18:48,polygon?12:6);
          same(bitmapDigest(pixels),expected,'C++ pixels');
          const changed=pixels.filter(pixel=>pixel!==0xff102030).length;
          check(line?changed===0:changed>0,'expected geometry effect');
          if(!line&&!polygon) check(pixels.includes(0xff993366),'far source column sampled');
          return {digest:expected,changed};
        } finally {
          if(src) await native('LICE__Destroy',src);
          await native('LICE__Destroy',dst);
        }
      });
  }

  for(const [kind,api] of [['blit-trailing','LICE_ScaledBlit'],['line-physical','LICE_ThickFLine'],
    ['background-inner','WDL_VirtualWnd_ScaledBlitBG']]) {
    await probe('windows-audit-'+kind,[api],
      'Compares newly covered clipping and physical drawing flags with C++.',async sdk=>{
        const expected=Number(await reference('probe-audit-physical-wide '+kind));
        const dst=await native('LICE_CreateBitmap',1,32,4);
        let src;
        try {
          same(await native('method',dst,'SetDrawingScale',384),384,'physical scaling enabled');
          await native('LICE_Clear',dst,0xff102030);
          if(kind==='line-physical') await sdk(api,dst,-20,0,46,3,0xffdc9118,1,0x20000,1);
          else if(kind==='blit-trailing') {
            src=await native('LICE_CreateBitmap',1,27000,4);
            same(await native('method',src,'SetDrawingScale',384),384,'scaled source');
            await native('LICE_Clear',src,0xff336699);
            await native('method',src,'WritePixels',40450,0,50,6,Array(300).fill(0xff993366));
            await sdk(api,dst,src,-16000,0,16032,4,10,0,27024,4,1,0);
          } else {
            src=await native('LICE_CreateBitmap',0,40128,8);
            await native('LICE_Clear',src,0xff336699);
            await native('LICE_FillRect',src,0,1,40128,1,0xffeeaa11,1,0);
            await native('LICE_FillRect',src,0,6,40128,1,0xff224466,1,0);
            await sdk(api,dst,{bitmap:src,margins:[3,2,3,2],outside:[2,2,2,2]},-20000,1,20064,2,0,1,32,2,1,0x10000000);
          }
          const pixels=await native('method',dst,'ReadPixels',0,0,48,6);
          same(bitmapDigest(pixels),expected,'C++ raster');
          check(pixels.includes(0xff102030)&&pixels.some(pixel=>pixel!==0xff102030),'visible draw with untouched pixels');
          return {digest:expected,changed:pixels.filter(pixel=>pixel!==0xff102030).length};
        } finally {
          if(src) await native('LICE__Destroy',src);
          await native('LICE__Destroy',dst);
        }
      });
  }

  await probe('windows-audit-polygon-scaled-short',['LICE_FillConvexPolygon'],
    'Compares underfilled polygons on a physically scaled bitmap.',async sdk=>{
      const expected=Number(await reference('probe-audit-drawing-scale polygon-short'));
      const dst=await native('LICE_CreateBitmap',1,12,8);
      try {
        same(await native('method',dst,'SetDrawingScale',384),384,'physical scaling enabled');
        await native('LICE_Clear',dst,0xff102030);
        const counts=[-1,0,1,2];
        for(const count of counts) await sdk('LICE_FillConvexPolygon',dst,null,null,count,0xffdc9118,1,0);
        const pixels=await native('method',dst,'ReadPixels',0,0,18,12);
        same(bitmapDigest(pixels),expected,'C++ no-op');
        check(pixels.every(pixel=>pixel===0xff102030),'all destination pixels unchanged');
        return {counts,digest:expected};
      } finally {
        await native('LICE__Destroy',dst);
      }
    });

  for (const [kind,api] of [['line-steep','LICE_ThickFLine'],['blit-negative','LICE_ScaledBlit'],
    ['background-scaled','WDL_VirtualWnd_ScaledBlitBG']]) {
    await probe('windows-audit-physical-'+kind,kind==='background-scaled'?[api,'LICE_FillRect']:[api],
      'Compares newly covered physical raster geometry against direct C++.',async sdk=>{
        const expected=Number(await reference('probe-audit-physical-wide '+kind));
        const steep=kind==='line-steep', background=kind==='background-scaled';
        const dst=await native('LICE_CreateBitmap',1,steep?131072:32,steep?8:4);
        let src;
        try {
          same(await native('method',dst,'SetDrawingScale',384),384,'destination drawing scale');
          await native('LICE_Clear',dst,0xff102030);
          if(steep) await sdk(api,dst,10000,2,10001,6,0xffdc9118,1,0,32768);
          else {
            const width=background?26752:27000;
            src=await native('LICE_CreateBitmap',1,width,background?8:4);
            same(await native('method',src,'SetDrawingScale',384),384,'source drawing scale');
            await native('LICE_Clear',src,0xff336699);
            if(background) {
              await sdk('LICE_FillRect',src,0,1,width,1,0xffeeaa11,1,0);
              await sdk('LICE_FillRect',src,0,6,width,1,0xff224466,1,0);
              same(await native('method',src,'ReadPixels',40127,1,1,1),[0xffeeaa11],'scaled rectangle reaches the physical right edge');
              same(await native('method',src,'ReadPixels',40127,9,1,1),[0xff224466],'second scaled rectangle');
              await sdk(api,dst,{bitmap:src,margins:[3,2,3,2],outside:[2,2,2,2]},-20000,1,20064,2,0,1,32,2,1,0);
            } else {
              await native('method',src,'WritePixels',40450,0,50,6,Array(300).fill(0xff993366));
              await sdk(api,dst,src,32,0,-15032,4,27000,0,-27001,4,1,0);
            }
          }
          const pixels=await native('method',dst,'ReadPixels',0,0,steep?32:48,steep?12:6);
          same(bitmapDigest(pixels),expected,'native physical raster');
          check(pixels.some(pixel=>pixel!==0xff102030),'actual drawing');
          check(new Set(pixels).size>1,'distinct pixel bands');
          return {digest:expected,colors:new Set(pixels).size};
        } finally {
          if(src) await native('LICE__Destroy',src);
          await native('LICE__Destroy',dst);
        }
      });
  }

  await probe('windows-audit-polygon-scaled-buffer',['LICE_FillConvexPolygon'],
    'Compares clipped scaled polygon coordinates from separate ranges in one buffer.',async sdk=>{
      const expected=Number(await reference('probe-audit-drawing-scale polygon-buffer'));
      const bitmap=await native('LICE_CreateBitmap',1,12,8);
      const buffer=await native('realloc_cmd_register_buf',null,40);
      try {
        same(await native('method',bitmap,'SetDrawingScale',384),384,'physical drawing scale');
        const storage=new DataView(new ArrayBuffer(40));
        [-7,9,7,-4,-3,1,6,5].forEach((n,i)=>storage.setInt32(4+i*4,n,true));
        await native('method',buffer,'WriteBytes',0,Array.from(new Uint8Array(storage.buffer)));
        await native('LICE_Clear',bitmap,0xff102030);
        await sdk('LICE_FillConvexPolygon',bitmap,{buffer,offset:4},{buffer,offset:20},4,0xffdc9118,1,0);
        const pixels=await native('method',bitmap,'ReadPixels',0,0,18,12);
        check(pixels.includes(0xffdc9118)&&pixels.includes(0xff102030),'visible clipped polygon');
        same(bitmapDigest(pixels),expected,'native polygon raster');
        return {scale:384,digest:expected};
      } finally {
        await reaper.native.release(buffer);
        await native('LICE__Destroy',bitmap);
      }
    });

  for(const [kind,api] of [['line','LICE_ThickFLine'],['blit','LICE_ScaledBlit'],['background','WDL_VirtualWnd_ScaledBlitBG']]) {
    await probe('windows-audit-physical-clip-'+kind,[api],
      'Compares the actual clipped raster of a scaled system bitmap.',async sdk=>{
        const expected=Number(await reference('probe-audit-physical-wide '+kind));
        const line=kind==='line', background=kind==='background';
        const dst=await native('LICE_CreateBitmap',1,line?2048:32,line?2048:4);
        let src;
        try {
          same(await native('method',dst,'SetDrawingScale',384),384,'destination uses actual drawing scale');
          await native('LICE_Clear',dst,0xff102030);
          if(line) await sdk(api,dst,-10000,10005,10005,-10000,0xffdc9118,1,0,16384);
          else {
            src=await native('LICE_CreateBitmap',background?0:1,background?40128:27000,background?8:4);
            if(!background) same(await native('method',src,'SetDrawingScale',384),384,'source uses actual drawing scale');
            await native('LICE_Clear',src,0xff336699);
            if(background) {
              await native('LICE_FillRect',src,0,1,40128,1,0xffeeaa11,1,0);
              await native('LICE_FillRect',src,0,6,40128,1,0xff224466,1,0);
              await sdk(api,dst,{bitmap:src,margins:[3,2,3,2],outside:[2,2,2,2]},-20000,1,20064,2,0,1,32,2,1,0);
            } else {
              await native('method',src,'WritePixels',40450,0,50,6,Array(300).fill(0xff993366));
              await sdk(api,dst,src,-15000,0,15032,4,0,0,27000,4,1,0);
            }
          }
          const pixels=await native('method',dst,'ReadPixels',0,0,line?32:48,line?16:6);
          if(background) check(pixels.includes(0xffeeaa11)&&pixels.includes(0xff224466),'real exterior colors rendered');
          else if(!line) check(pixels.includes(0xff336699)&&pixels.includes(0xff993366),'both far source bands rendered');
          else check(pixels.includes(0xffdc9118)&&pixels.includes(0xff102030),'thick corner line is clipped and drawn');
          same(bitmapDigest(pixels),expected,'native physical raster');
          return {scale:384,digest:expected};
        } finally {
          if(src) await native('LICE__Destroy',src);
          await native('LICE__Destroy',dst);
        }
      });
  }

  for(const [kind,api] of [['resize','LICE__resize'],['resize-unscaled','LICE__resize'],
    ['line','LICE_ThickFLine'],['line-thin','LICE_ThickFLine'],['line-down','LICE_ThickFLine'],['polygon','LICE_FillConvexPolygon'],
    ['blit','LICE_ScaledBlit'],['background','WDL_VirtualWnd_ScaledBlitBG']]) {
    await probe('windows-audit-drawing-scale-'+kind,[api],
      'Compares native 1.5× drawing or retained storage on a managed Windows system bitmap.',async sdk=>{
        const raw=(await reference('probe-audit-drawing-scale '+kind)).trim().split(/\s+/).map(Number);
        const dest=await native('LICE_CreateBitmap',1,12,8);
        let source, previous;
        try {
          const unscaled=kind==='resize-unscaled';
          const scale=kind==='line-down'?128:384;
          if(!unscaled) {
            previous=(await native('LICE__GetBits',dest,'view')).view;
            same(await native('method',dest,'SetDrawingScale',scale),scale,'the SDK enabled real drawing scaling');
            same(await native('method',previous,'ReadSpan',0,1).then(()=>null,error=>error.code),'INVALID_HANDLE','prior storage view invalidated');
          }
          await native('LICE_Clear',dest,0xff102030);
          const before=await native('LICE__GetBits',dest);
          same([before.width,before.height],unscaled?[12,8]:[12*scale/256,8*scale/256],'physical view reflects the allocation');
          if(kind.startsWith('resize')) {
            const shrunk=await sdk(api,dest,-4,-3);
            const w=await native('LICE__GetWidth',dest),h=await native('LICE__GetHeight',dest);
            const stride=await native('LICE__GetRowSpan',dest);
            const blocked=await native('LICE_Clear',dest,0).then(()=>null,error=>error.code);
            same(blocked,'INVALID_ARGUMENT','drawing cannot address a negative logical extent');
            const restored=await sdk(api,dest,12,8);
            const pixels=(await native('LICE__GetBits',dest)).pixels;
            same([+shrunk,w,h,stride,1,+restored,bitmapDigest(pixels)],raw,'negative resize and retained native bytes');
            check(raw[4]===1&&pixels.every(pixel=>pixel===0xff102030),'old storage survives the resize');
            return {w,h,stride,restored,digest:raw.at(-1)};
          }
          if(kind.startsWith('line')) await sdk(api,dest,1,2,9,5,0xffdc9118,1,0,kind==='line-thin'?1:3);
          else if(kind==='polygon') await sdk(api,dest,[1,9,7,2],[1,2,6,5],4,0xffdc9118,1,0);
          else {
            source=await native('LICE_CreateBitmap',0,12,8);
            await native('LICE_Clear',source,0xff336699);
            await native('LICE_FillRect',source,4,1,4,6,0xff993366,1,0);
            if(kind==='blit') await sdk(api,dest,source,1,1,10,6,0,0,12,8,1,0);
            else await sdk(api,dest,source,1,1,10,6,0,0,12,8,1,0);
          }
          const actual=await native('LICE__GetBits',dest);
          check(actual.pixels.some(pixel=>pixel!==0xff102030),'physical raster actually changes');
          same(bitmapDigest(actual.pixels),raw[0],'native physical raster');
          return {width:actual.width,height:actual.height,digest:raw[0]};
        } finally {
          if(previous) await reaper.native.release(previous).catch(()=>{});
          if(source) await native('LICE__Destroy',source);
          await native('LICE__Destroy',dest);
        }
      });
  }

  await probe('windows-audit-color-theme-struct',['GetColorThemeStruct'],
    'Compares the SDK structure size and every enumerated integer theme color against a native snapshot.',async sdk=>{
      const expected=(await reference('probe-audit-theme-colors all')).split(' ').map(Number);
      const actual=await sdk('GetColorThemeStruct',null);
      const keys=Object.keys(actual.returnValue).sort();
      const encoded=keys.map(key=>key+'\0'+actual.returnValue[key]+'\0').join('');
      const digest=hashBytes(new TextEncoder().encode(encoded));
      check(keys.length>50 && actual.out.szOut>0 && keys.every(key=>Number.isInteger(actual.returnValue[key])),
        'live structured color snapshot');
      same([actual.out.szOut,keys.length,digest],expected,'C++ theme size, count and digest');
      return {size:actual.out.szOut,count:keys.length,digest};
    });

  await probe('windows-audit-theme-font-snapshot',['GetColorThemeStruct'],
    'Matches both standalone Windows theme fonts and the color digest to isolated C++ reads.',async sdk=>{
      const value=await sdk('GetColorThemeStruct','fonts');
      const result=value.returnValue;
      const expected=(await reference('probe-audit-theme-colors all')).trim().split(/\s+/).map(Number);
      const keys=Object.keys(result.colors).sort();
      const encoded=keys.map(key=>key+'\0'+result.colors[key]+'\0').join('');
      same([value.out.szOut,keys.length,hashBytes(new TextEncoder().encode(encoded))],expected,'native colors and structure extent');
      const fields=['height','width','escapement','orientation','weight','italic','underline','strikeOut','charSet',
        'outPrecision','clipPrecision','quality','pitchAndFamily'];
      let copied=0;
      for(const [index,name] of [[-1,'timeline'],[-2,'item']]) {
        const numbers=(await reference(`probe-audit-font-index ${index} 0`)).trim().split(/\s+/).map(Number);
        const actual=result.fonts[name];
        if(numbers.length===1 && numbers[0]===0) { same(actual,0,'native fallback'); continue; }
        check(actual && typeof actual==='object','native font present');
        same(fields.map(key=>actual[key]),numbers.slice(0,fields.length),'matches native LOGFONT fields');
        same(actual.face,String.fromCharCode(...numbers.slice(fields.length)),'native font name');
        copied++;
      }
      check(copied>0,'stock theme supplies a LOGFONT');
      return {colorCount:keys.length,fonts:result.fonts};
    });

  await probe('windows-audit-theme-scalar-prefix',['GetColorThemeStruct'],
    'Compares verified Windows ColorTheme scalar fields and their legacy SDK aliases.',async sdk=>{
      const [bytes,aliases,...expected]=(await reference('probe-audit-theme-prefix get')).trim().split(/\s+/).map(Number);
      const result=await sdk('GetColorThemeStruct','fields');
      const keys=['timeline_fontcolor','mediaitem_fontcolor','itembgcolor','DEPRRECATED_itembgselcolor',
        'timeline_bgcolor','timeline_selbgcolor','itemfadescolor','itemfadedgecolor'];
      same(aliases,1,'native structure agrees with named legacy fields');
      same([result.out.szOut,...keys.map(key=>result.returnValue[key])],[bytes,...expected],'typed fields from C++');
      return {bytes,fields:keys.length};
    });

  await probe('windows-audit-theme-array-prefix',['GetColorThemeStruct'],
    'Compares envelope, track background, peak and grid colors from the live structure.',async sdk=>{
      const [bytes,base,...raw]=(await reference('probe-audit-theme-prefix arrays')).trim().split(/\s+/).map(Number);
      same([base,...raw.slice(0,7)],Array(8).fill(1),'SDK indices confirm the extended scalar layout');
      const expected=raw.slice(7);
      const result=await sdk('GetColorThemeStruct','fields');
      const fields=result.returnValue;
      check(Array.isArray(fields.envelopecolors),'copied envelope color array');
      same([result.out.szOut,...fields.envelopecolors,...fields.trackbgs,...fields.peaks,fields.cursor,...fields.grid_lines],
        [bytes,...expected.slice(8,26),...expected.slice(28,30),...expected.slice(35,38)],'native theme arrays and scalar');
      return {bytes,envelopes:fields.envelopecolors.length,peakColors:fields.peaks.length};
    });

  await probe('windows-audit-theme-midi-colors',['GetColorThemeStruct'],
    'Matches fifteen MIDI theme fields against the verified legacy C++ layout.',async sdk=>{
      const [bytes,base,aliases,...expected]=(await reference('probe-audit-theme-prefix midi')).trim().split(/\s+/).map(Number);
      same([base,aliases],[1,1],'legacy typed indices confirm the MIDI layout');
      const {returnValue:value,out}=await sdk('GetColorThemeStruct','fields');
      same([out.szOut,...value.midi_ruler,...value.midi_grid,...value.midi_trackbg,value.midi_endpt,
        value.midi_notebg,value.midi_notefg,value.midi_itemctls,value.midi_editcursor,...value.midi_pkey],
        [bytes,...expected],'MIDI theme colors byte-for-byte against C++');
      check(new Set(expected).size>2,'actual MIDI colors differ');
      return {bytes,colors:expected.length};
    });

  await probe('windows-audit-theme-indexed-colors',['GetColorThemeStruct'],
    'Compares additional published color indices and their positions in the C++ theme.',async sdk=>{
      const [bytes,base,...expected]=(await reference('probe-audit-theme-prefix indexed')).trim().split(/\s+/).map(Number);
      const {returnValue:theme,out}=await sdk('GetColorThemeStruct','fields');
      const keys=['marker','region','grid_startofbeat','midi_pkeytext','timeline_selbgcolor2','midi_offscreennote','midi_offscreennotesel'];
      same([out.szOut,base],[bytes,1],'native layout and structure size');
      const verified=[];
      for(let i=0;i<keys.length;++i) {
        const key=keys[i];
        if(expected[2*i]) {
          same(theme[key],expected[2*i+1],'SDK color '+key);
          verified.push(key);
        } else same(theme[key],undefined,'incompatible field is skipped');
      }
      check(verified.length>=3,'several additional structure fields match legacy indices');
      return {bytes,verified};
    });

  await probe('windows-audit-theme-group-colors',['GetColorThemeStruct'],
    'Compares all group colors after the host confirms the legacy indices.',async sdk=>{
      const [bytes,base,anchors,...colors]=(await reference('probe-audit-theme-prefix group')).trim().split(/\s+/).map(Number);
      same([base,anchors],[1,1],'SDK confirms all 32 group colors');
      const result=await sdk('GetColorThemeStruct','fields');
      same([result.out.szOut,result.returnValue.group_colors],[bytes,colors],'native group colors');
      check(new Set(colors).size>1,'the host contains multiple group colors');
      return {bytes,colors:colors.length};
    });

  await probe('windows-audit-theme-panel-colors',['GetColorThemeStruct'],
    'Compares Docker, mixer, track-panel and item-envelope fields with C++.',async sdk=>{
      const [bytes,base,valid,...colors]=(await reference('probe-audit-theme-prefix panel')).trim().split(/\s+/).map(Number);
      same([base,valid],[1,1],'legacy indices confirm the native layout');
      const result=await sdk('GetColorThemeStruct','fields');
      const value=result.returnValue;
      same([result.out.szOut,...value.docker,...value.mcp_fx,...value.mcp_sends,...value.trackpanel_text,...value.env_item],
        [bytes,...colors],'native theme colors');
      check(new Set(colors).size>1,'several different host colors');
      return {bytes,fields:colors.length};
    });

  await probe('windows-audit-theme-early-fields',['GetColorThemeStruct'],
    'Compares additional native theme fields with the individually validated host indices.',async sdk=>{
      const [bytes,anchor,...raw]=(await reference('probe-audit-theme-prefix early')).trim().split(/\s+/).map(Number);
      same([anchor,raw.length],[1,36],'expected Windows prefix');
      const result=await sdk('GetColorThemeStruct','fields');
      same(result.out.szOut,bytes,'actual SDK structure size');
      const keys=['offlinetext','seltrack','seltrack2','item_grouphl','vu_dointerlace','vu_intcol','button_bg',
        'fader_armed_butnotrec','main_textshadow','env_mute_track','env_mute_sends','itembgcolor2',
        'itembgsel','fader_armed_bg','peakssel2'];
      const observed=[];
      let offset=0;
      for(const [i,key] of keys.entries()) {
        const pairs=raw.slice(offset,offset+(i<12?2:4));
        offset+=pairs.length;
        if(pairs[0]!==1||(pairs.length>2&&pairs[2]!==1)) {
          check(!(key in result.returnValue),'unconfirmed theme field omitted');
          continue;
        }
        same(result.returnValue[key],pairs.length===2?pairs[1]:[pairs[1],pairs[3]],key);
        observed.push(key);
      }
      check(observed.length>0,'real theme fields confirmed');
      return {bytes,fields:observed};
    });

  await probe('windows-audit-theme-appearance',['GetColorThemeStruct'],
    'Checks the native ColorTheme prefix and individual field indices.',async sdk=>{
      const [bytes,anchor,...raw]=(await reference('probe-audit-theme-prefix appearance')).trim().split(/\s+/).map(Number);
      same([anchor,raw.length],[1,90],'validated C++ prefix');
      const actual=await sdk('GetColorThemeStruct','fields');
      same(actual.out.szOut,bytes,'native byte count');
      const groups=[
        [153,1,'mediaitem_fontcolor_sel'],[154,2,'mediaitem_fontcolor_floating'],[156,2,'peaksedge'],
        [158,2,'peaksedge_sel'],[160,2,'midi_inline_trackbg'],[162,1,'vu_midi'],[163,1,'fadezone_drawmode'],
        [164,1,'fadezone_color'],[165,1,'cursor_altblink'],[166,1,'playcursor_drawmode'],[167,1,'playcursor_color'],
        [168,1,'itemfadedgecolor_drawmode'],[169,1,'guideline_color'],[170,1,'guideline_drawmode'],
        [171,1,'fadearea_drawmode'],[172,1,'fadearea_color'],[173,1,'midi_noteon_flash'],
        [174,1,'toolbar_button_text'],[175,1,'toolbararmed_color'],[176,1,'toolbararmed_drawmode'],
        [177,2,'track_divline'],[179,2,'envlane_divline'],[181,1,'mcp_sends_midihw'],[182,1,'tcp_locked_drawmode'],
        [183,1,'tcp_locked_color'],[184,1,'selitem_tag'],[185,1,'activetake_tag'],[186,1,'midifont_col_dark'],
        [187,1,'midifont_col_light'],[188,1,'midioct'],[189,1,'midioct_inline'],[190,1,'midi_selbgcol'],
        [191,1,'midi_selbgmode'],[192,1,'arrange_bg'],[193,1,'mcp_fxparm_normal'],[194,1,'mcp_fxparm_bypassed'],
        [195,1,'mcp_fxparm_offlined'],[196,1,'env_item_pitch'],[197,1,'main_resize_color'],
      ];
      const available=[];
      for(const [index,count,key] of groups) {
        const offset=(index-153)*2;
        const entries=raw.slice(offset,offset+count*2);
        if(entries.filter((_,i)=>i%2===0).every(flag=>flag===1)) {
          const fields=entries.filter((_,i)=>i%2===1);
          same(actual.returnValue[key],count===1?fields[0]:fields,key);
          available.push(key);
        } else check(!(key in actual.returnValue),'unconfirmed field withheld');
      }
      check(available.length>0,'verified appearance fields exposed');
      return {bytes,available};
    });

  await probe('windows-audit-theme-marquee-ruler',['GetColorThemeStruct'],
    'Compares new named fields against the host structure and legacy color indices.',async sdk=>{
      const [bytes,verified,...raw]=(await reference('probe-audit-theme-prefix ruler')).trim().split(/\s+/).map(Number);
      const result=await sdk('GetColorThemeStruct','fields');
      same([result.out.szOut,verified],[bytes,1],'native prefix anchor');
      const groups=[['marquee',2],['midi_notemute',2],['timesel_drawmode',1],['marquee_drawmode',1],
        ['itembg_drawmode',1],['ruler_lane_bgcolor',3],['ruler_lane_textcolor',3]];
      const supported=[];
      let offset=0;
      for(const [key,size] of groups) {
        const values=raw.slice(offset,offset+size*2);
        offset+=size*2;
        if(values.filter((_,i)=>!(i%2)).every(flag=>flag===1)) {
          const expected=values.filter((_,i)=>i%2);
          same(result.returnValue[key],size===1?expected[0]:expected,key);
          supported.push(key);
        } else check(!(key in result.returnValue),'unconfirmed field withheld: '+key);
      }
      check(supported.length>0,'at least one new field was confirmed');
      return {bytes,supported};
    });

  await probe('windows-audit-theme-label-fonts',['GetColorThemeStruct'],
    'Compares the two verified native label LOGFONT fields.',async sdk=>{
      const [bytes,...expected]=(await reference('probe-audit-label-fonts yes')).trim().split(/\s+/).map(Number);
      const result=await sdk('GetColorThemeStruct','fonts');
      const toFields=font=>[font.height,font.width,font.escapement,font.orientation,font.weight,
        font.italic,font.underline,font.strikeOut,font.charSet,font.quality];
      const fields=result.returnValue.fonts;
      same([result.out.szOut,...toFields(fields.label),...toFields(fields.label2)],[bytes,...expected],'native fonts and structure size');
      check(expected.some(value=>value!==0),'host provides initialized font data');
      return {bytes,fonts:[fields.label.face,fields.label2.face]};
    });

  await probe('windows-audit-theme-window-mixer-colors',['GetColorThemeStruct'],
    'Compares native window, mixer and VU-meter fields.',async sdk=>{
      const [bytes,base,anchors,...expected]=(await reference('probe-audit-theme-prefix mixer')).trim().split(/\s+/).map(Number);
      same([base,anchors],[1,1],'SDK layout anchors');
      const {returnValue:theme,out}=await sdk('GetColorThemeStruct','fields');
      const values=[theme.main_bg,theme.main_text,...theme.main_3d,theme.main_editbk,theme.timesigmarker,
        ...theme.vu,theme.mixerbg_color,theme.tracklistbg_color];
      same([out.szOut,...values],[bytes,...expected],'native theme values');
      check(new Set(values).size>1,'actual theme colors differ');
      return {bytes,fields:values.length};
    });

  await probe('windows-audit-dock-preference-read',['GetConfigWantsDock'],
    'Checks that the read observes the stored SDK setting under the exact entry namespace.',async (sdk,mode)=>{
      const key='SDK225_read_'+mode;
      const original=await native('GetConfigWantsDock',key);
      const plain=()=>reference('probe-audit-dock-read '+key).then(Number);
      const before=await plain();
      try {
        await native('Dock_UpdateDockID',key,11);
        const scoped=[];
        for(const prefix of menuPrefixes) scoped.push(Number(await reference('probe-audit-dock-read '+prefix+'_'+key)));
        const unscoped=await plain();
        check(scoped.includes(11),'the C++ host sees the update under the entry identifier');
        check(before!==11,'plain identifier provides an independent control');
        same(unscoped,before,'plain identifier remains independent');
        const value=await sdk('GetConfigWantsDock',key);
        same(value,11,'read the SDK preference');
        return {value,unscopedBefore:before,unscopedAfter:unscoped,entryMatch:true};
      } finally { await native('Dock_UpdateDockID',key,original); }
    });

  await probe('windows-audit-context-menu-roles',['GetContextMenu'],
    'Compares the four actual native menu roles and uses every returned token in SDK menu processing.',async sdk=>{
      const section=await native('SectionFromUniqueID',0);
      const roles=[];
      for(let role=0;role<4;++role) {
        const [exists,items]=(await reference('probe-audit-menu-role '+role)).split(' ').map(Number);
        const menu=await sdk('GetContextMenu',role);
        same(Boolean(menu),Boolean(exists),'host menu presence at role '+role);
        if(menu) {
          check(menu.handle && items>0,'SDK populated menu role '+role);
          await native('kbd_reprocessMenu',menu,section);
          same(await sdk('GetContextMenu',role),menu,'same live role after processing');
        }
        roles.push({role,items,present:Boolean(menu)});
      }
      check(roles.some(entry=>entry.present),'live native context menus');
      return roles;
    });

  const bytesFor=text=>new TextEncoder().encode(text);
  const liceReference=async (kind,system,variant)=>
    (await reference(`probe-audit-lice-handles ${kind} ${system} ${variant}`)).split(' ').map(Number);

  await probe('windows-audit-sdk-reprocess',['kbd_reprocessMenu'],
    'Compares native menu reprocessing and the bridge on a controlled host menu mutation.',async sdk=>{
      const inspect=operation=>reference('probe-audit-menu-reprocess '+operation).then(v=>v.split(' ').map(Number));
      const menu=await native('GetContextMenu',0);
      const section=await native('SectionFromUniqueID',0);
      check(menu?.handle && section?.handle,'actual track context menu');
      try {
        const prepared=await inspect('prepare');
        same(prepared.slice(0,2),[1,1],'controlled menu fixture installed');
        const direct=await inspect('direct');
        if(direct.every((value,index)=>value===prepared[index]))
          blocked('The SDK reprocessing did not modify the fixture menu items.');
        same(await inspect('prepare'),prepared,'same pristine fixture restored');
        await sdk('kbd_reprocessMenu',menu,section);
        const applied=await inspect('inspect');
        same(applied,direct,'actual host menu change agrees');
        return {prepared,direct,applied};
      } finally { await inspect('clean'); }
    });

  await probe('windows-audit-sdk-lice-bits',['LICE__GetBits'],
    'Checks a logical bitmap snapshot across memory and system surfaces plus the 8,192 pixel boundary.',async sdk=>{
      const rows=[];
      for(const [system,variant,width,height] of [[0,0,7,5],[1,0,7,5],[0,1,128,64],[1,1,128,64],[0,2,129,64]]) {
        const bmp=await native('LICE_CreateBitmap',system,width,height);
        try {
          await native('LICE_Clear',bmp,0xff102030);
          for(const [x,y,color] of [[1,0,0xff445566],[width-1,height-1,0xffaabbcc],[0,height-1,0xff778899]])
            await native('LICE_PutPixel',bmp,x,y,color,1,0);
          const expected=await liceReference('bits',system,variant);
          if(variant===2) {
            same(await sdk('LICE__GetBits',bmp).then(()=>null,error=>error.code),'INVALID_ARGUMENT','snapshot limit');
            const first=await native('method',bmp,'ReadPixels',0,0,width,32);
            const second=await native('method',bmp,'ReadPixels',0,32,width,32);
            same(bitmapDigest([...first,...second]),expected[4],'rectangle reads preserve the larger bitmap');
            rows.push({system,width,height,returned:0,digest:expected[4]});
            continue;
          }
          const value=await sdk('LICE__GetBits',bmp);
          same([1,value.width,value.height,value.pixels.filter(c=>c!==0xff102030).length,bitmapDigest(value.pixels)],
            expected,'native row stride and pixels');
          same(value.pixels.length,width*height,'snapshot count');
          rows.push({system,width,height,returned:value.pixels.length,digest:expected[4]});
        } finally { await native('LICE__Destroy',bmp); }
      }
      return rows;
    });

  await probe('windows-audit-live-pixel-view',['LICE__GetBits'],
    'Checks physical pixel order, live read and write visibility, and invalidation after resize.',async sdk=>{
      const bitmap=await native('LICE_CreateBitmap',1,4,3);
      let pixels;
      try {
        await native('LICE_Clear',bitmap,0xff102030);
        await native('LICE_PutPixel',bitmap,0,2,0xffaabbcc,1,0);
        pixels=await sdk('LICE__GetBits',bitmap,'view');
        check(pixels?.view?.handle,'borrowed pixel view');
        const firstY=pixels.flipped ? 2 : 0;
        const get=()=>native('method',pixels.view,'ReadSpan',0,2);
        const first=firstY===2 ? 0xffaabbcc : 0xff102030;
        same(await get(),[first,0xff102030],'native row ordering');
        await native('method',pixels.view,'WriteSpan',0,[0xff44cc55]);
        same(await native('LICE_GetPixel',bitmap,0,firstY),0xff44cc55,'write is visible in the bitmap');
        await native('LICE_PutPixel',bitmap,1,firstY,0xffcc4433,1,0);
        same(await get(),[0xff44cc55,0xffcc4433],'native writes update the view');
        await native('LICE__resize',bitmap,5,3);
        same(await get().then(()=>null,e=>e.code),'INVALID_HANDLE','resize invalidates the prior view');
        await native('LICE__resize',bitmap,4,3);
        same(await get().then(()=>null,e=>e.code),'INVALID_HANDLE','restored dimensions do not revive the prior view');
        return {rowSpan:pixels.rowSpan,flipped:pixels.flipped,live:true,invalidated:true};
      } finally {
        if (pixels) await reaper.native.release(pixels.view);
        await native('LICE__Destroy',bitmap);
      }
    });

  await probe('windows-audit-wide-lice',[
    'LICE_CreateBitmap','LICE__resize','LICE_ScaledBlit','LICE_FillConvexPolygon','LICE_ThickFLine','WDL_VirtualWnd_ScaledBlitBG',
  ],'Measures bitmap dimensions and rendered pixels for larger WDL geometry against C++.',async sdk=>{
    const expected=JSON.parse(await reference('probe-audit-wide-lice all'));
    const dest=await native('LICE_CreateBitmap',0,32,16);
    const src=await sdk('LICE_CreateBitmap',0,2048,4);
    const dims=async bitmap=>[await native('LICE__GetWidth',bitmap),await native('LICE__GetHeight',bitmap)];
    const clear=()=>native('LICE_Clear',dest,0xff102030);
    const hash=async()=>bitmapDigest(await native('method',dest,'ReadPixels',0,0,32,16));
    const actual=[];
    try {
      actual.push(await dims(src));
      actual.push([Number(await sdk('LICE__resize',src,4,2048)),...await dims(src)]);
      await sdk('LICE__resize',src,2048,4);
      await native('LICE_Clear',src,0xff3050a0);
      const blank=bitmapDigest(Array(32*16).fill(0xff102030));
      await clear();
      await sdk('LICE_ScaledBlit',dest,src,0,0,32,16,384,0,1200,4,1,0);
      actual.push(await hash());
      await clear();
      const x=Array.from({length:72},(_,i)=>i%36*80-1400), y=x.map((_,i)=>i<36?3:13);
      await sdk('LICE_FillConvexPolygon',dest,x,y,x.length,0xffdc9118,1,0);
      actual.push(await hash());
      await clear();
      await sdk('LICE_ThickFLine',dest,-1400.25,7.5,1400.75,7.5,0xffdc9118,1,0,513);
      actual.push(await hash());
      await clear();
      await sdk('WDL_VirtualWnd_ScaledBlitBG',dest,src,-3,0,1600,16,0,0,600,16,1,0);
      actual.push(await hash());
      check(expected.slice(2).every(value=>value!==blank),'native operations produced visible graphics');
      same(actual,expected,'native dimensions and pixel digests');
      await clear();
      same(await sdk('WDL_VirtualWnd_ScaledBlitBG',dest,src,-8000000,0,1,1,8000000,0,32,16,1,0),
        false,'disjoint clip reports no drawing');
      same(await hash(),blank,'disjoint destination and clip leave the bitmap unchanged');
      return {created:actual[0],resized:actual[1],pixelDigests:actual.slice(2)};
    } finally {
      await native('LICE__Destroy',src);
      await native('LICE__Destroy',dest);
    }
  });

  await probe('windows-audit-physical-pixel-storage',['LICE__GetBits'],
    'Compares cross-row writes and stride padding against a native system bitmap.',async sdk=>{
      const expected=JSON.parse(await reference('probe-physical-pixels storage'));
      const bitmap=await native('LICE_CreateBitmap',1,7,3);
      let binding,second;
      try {
        await native('LICE_Clear',bitmap,0xff102030);
        binding=await sdk('LICE__GetBits',bitmap,'storage');
        const {view,rowSpan,flipped}=binding;
        check(rowSpan>7,'the system bitmap must have physical padding');
        same([rowSpan,flipped],expected.slice(0,2),'native physical layout');
        const get=()=>native('method',view,'ReadSpan',6,rowSpan-5);
        same(await get(),expected[2],'zero padding and read across two rows');
        const colors=Array.from({length:rowSpan-5},(_,i)=>0xff00ff00+i);
        await native('method',view,'WriteSpan',6,colors);
        same(await get(),expected[3],'cross-row write includes padding');
        const y=flipped ? 2 : 0;
        same(await native('LICE_GetPixel',bitmap,6,y),colors[0],'host sees the write in the first physical row');
        same(await native('LICE_GetPixel',bitmap,0,1),colors.at(-1),'host sees the next row');
        second=await native('LICE__GetBits',bitmap,'storage');
        same(await native('method',second.view,'ReadSpan',6,rowSpan-5),colors,'a second view keeps written padding');
        await native('LICE__resize',bitmap,5,3);
        same(await get().then(()=>null,e=>e.code),'INVALID_HANDLE','resize invalidates physical address');
        return {rowSpan,flipped,paddingBytes:(rowSpan-7)*4,crossRows:true,stale:true};
      } finally {
        if(binding) await reaper.native.release(binding.view);
        if(second) await reaper.native.release(second.view);
        await native('LICE__Destroy',bitmap);
      }
    });

  await probe('windows-audit-wide-integer-and-background',['LICE_ScaledBlit','WDL_VirtualWnd_ScaledBlitBG','LICE_ThickFLine'],
    'Matches C++ pixels for a 40,000-pixel source origin and a clipped 40,000-pixel virtual background.',async sdk=>{
      const expected=(await reference('probe-audit-wide-clip compare')).trim().split(/\s+/).map(Number);
      const dst=await native('LICE_CreateBitmap',0,32,2);
      const src=await native('LICE_CreateBitmap',0,40128,2);
      const tile=await native('LICE_CreateBitmap',0,16,2);
      try {
        const clear=()=>native('LICE_Clear',dst,0xff102030), read=async()=>bitmapDigest((await native('LICE__GetBits',dst)).pixels);
        await clear();
        await native('LICE_Clear',src,0xff001122);
        await native('LICE_FillRect',src,40000,0,32,2,0xff336699,1,0);
        await sdk('LICE_ScaledBlit',dst,src,0,0,32,2,40000,0,32,2,1,0);
        const origin=await read();
        await clear();
        await native('LICE_Clear',tile,0xff885544);
        await sdk('WDL_VirtualWnd_ScaledBlitBG',dst,tile,-39984,0,40000,2,0,0,16,2,1,0);
        const background=await read();
        await native('LICE_Clear',src,0xff102030);
        await sdk('LICE_ThickFLine',src,2,0,10,1,0xff118833,1,0,1024);
        const stroke=bitmapDigest(await native('method',src,'ReadPixels',0,0,32,2));
        same([origin,background,stroke],expected,'native integer and clipped output pixels');
        check([background,stroke].every(hash=>hash!==bitmapDigest(Array(64).fill(0xff102030))),'both clipped shapes drew pixels');
        return {sourceOrigin:40000,backgroundWidth:40000,strokeWidth:1024,digests:expected};
      } finally {
        for(const bm of [tile,src,dst]) await native('LICE__Destroy',bm);
      }
    });

  await probe('windows-audit-polygon-coordinate-buffers',['LICE_FillConvexPolygon'],
    'Reads signed coordinates across two managed ranges and compares the drawn polygon with C++.',async sdk=>{
      const expected=JSON.parse(await reference('probe-audit-wide-lice all'))[3];
      const dst=await native('LICE_CreateBitmap',0,32,16);
      const buffer=await native('realloc_cmd_register_buf',null,584);
      try {
        const data=new DataView(new ArrayBuffer(584));
        for(let index=0;index<72;index++) {
          data.setInt32(4+index*4,index%36*80-1400,true);
          data.setInt32(296+index*4,index<36?3:13,true);
        }
        await native('method',buffer,'WriteBytes',0,Array.from(new Uint8Array(data.buffer)));
        await native('LICE_Clear',dst,0xff102030);
        const x={buffer,offset:4};
        await sdk('LICE_FillConvexPolygon',dst,x,{buffer,offset:296},72,0xffdc9118,1,0);
        const digest=bitmapDigest((await native('LICE__GetBits',dst)).pixels);
        same(digest,expected,'equal polygon pixel digest');
        same(await sdk('LICE_FillConvexPolygon',dst,x,{buffer,offset:300},72,0xffdc9118,1,0)
          .then(()=>null,e=>e.code),'INVALID_ARGUMENT','rejects a vertex range outside the buffer');
        return {vertices:72,digest};
      } finally {
        await reaper.native.release(buffer);
        await native('LICE__Destroy',dst);
      }
    });

  for(const [kind,api] of [['create','LICE_CreateBitmap'],['resize','LICE__resize']]) {
    await probe('windows-audit-system-extents-'+kind,[api],
      'Matches negative extents that leave no system bitmap storage, then reconstructs the bitmap.',async sdk=>{
        const creating=kind==='create',width=creating?-11:12,height=-4;
        const raw=(await reference('probe-audit-graphics-edge system-extent-'+kind)).trim().split(/\s+/).map(Number);
        const bitmap=creating?await sdk(api,1,width,height):await native('LICE_CreateBitmap',1,8,8);
        try {
          const changed=creating?Boolean(handle(bitmap)):await sdk(api,bitmap,width,height);
          const w=await native('LICE__GetWidth',bitmap),h=await native('LICE__GetHeight',bitmap);
          const empty=(await native('LICE__GetBits',bitmap))===null;
          const rebuilt=await native('LICE__resize',bitmap,8,8);
          await native('LICE_Clear',bitmap,0xffcc2266);
          const pixel=await native('LICE_GetPixel',bitmap,7,7);
          same([+changed,w,h,+empty,+rebuilt,pixel],raw,'SDK extent, return and rebuilt pixels');
          check(empty&&rebuilt&&pixel===0xffcc2266,'empty extent and actual restored pixels');
          const extreme=creating?sdk(api,1,-2147483648,-4):sdk(api,bitmap,12,-2147483648);
          const rejection=await extreme.then(async result=>{
            if(creating) await native('LICE__Destroy',result);
            return null;
          },error=>error.code);
          same(rejection,'INVALID_ARGUMENT','reject extents outside the arithmetic range');
          return {w,h,empty,rebuilt};
        } finally { await native('LICE__Destroy',bitmap); }
      });
    await probe('windows-audit-empty-system-height-'+kind,[api],
      'Compares a negative system height before pixel allocation and then draws after reconstruction.',async sdk=>{
        const expected=(await reference(`probe-audit-graphics-edge system-${kind}-height`)).trim().split(/\s+/).map(Number);
        const bitmap=kind==='create'?await sdk(api,1,8,-3):await native('LICE_CreateBitmap',1,0,0);
        try {
          const status=kind==='create'?Boolean(handle(bitmap)):await sdk(api,bitmap,8,-3);
          const w=await native('LICE__GetWidth',bitmap),h=await native('LICE__GetHeight',bitmap);
          const empty=(await native('LICE__GetBits',bitmap))===null;
          const restored=await native('LICE__resize',bitmap,8,8);
          await native('LICE_Clear',bitmap,0xffcc2266);
          const pixel=await native('LICE_GetPixel',bitmap,7,7);
          same([+status,w,h,+empty,+restored,pixel],expected,'native dimensions, status, empty storage and rebuilt pixels');
          check(empty&&restored&&pixel===0xffcc2266,'system bitmap actually recovered storage');
          return {w,h,empty,restored};
        } finally { await native('LICE__Destroy',bitmap); }
      });
    await probe('windows-audit-negative-system-bitmap-'+kind,[api],
      'Matches the Windows system-bitmap empty-width rounding and reconstruction in C++.',async sdk=>{
        const expected=(await reference('probe-audit-graphics-edge system-'+kind)).trim().split(/\s+/).map(Number);
        const bitmap=kind==='create'?await sdk(api,1,-3,8):await native('LICE_CreateBitmap',1,8,8);
        try {
          const status=kind==='create'?Boolean(handle(bitmap)):await sdk(api,bitmap,-3,8);
          const w=await native('LICE__GetWidth',bitmap),h=await native('LICE__GetHeight',bitmap);
          const empty=(await native('LICE__GetBits',bitmap))===null;
          const restored=await native('LICE__resize',bitmap,8,8);
          await native('LICE_Clear',bitmap,0xffcc2266);
          const pixel=await native('LICE_GetPixel',bitmap,7,7);
          same([+status,w,h,+empty,+restored,pixel],expected,'SDK empty result, dimensions and new pixels');
          check(empty&&restored&&pixel===0xffcc2266,'system storage was recreated');
          return {w,h,empty,restored,pixel};
        } finally { await native('LICE__Destroy',bitmap); }
      });
    await probe('windows-audit-negative-memory-bitmap-'+kind,[api],
      'Compares negative memory-bitmap dimensions and the transition back to live pixel storage.',async sdk=>{
        const expected=(await reference('probe-audit-graphics-edge '+kind)).trim().split(/\s+/).map(Number);
        const bitmap=kind==='create'?await sdk(api,0,-3,8):await native('LICE_CreateBitmap',0,8,8);
        try {
          const status=kind==='create'?Boolean(handle(bitmap)):await sdk(api,bitmap,-3,8);
          const w=await native('LICE__GetWidth',bitmap), h=await native('LICE__GetHeight',bitmap);
          const empty=(await native('LICE__GetBits',bitmap))===null;
          const restored=await native('LICE__resize',bitmap,8,8);
          await native('LICE_Clear',bitmap,0xffcc2266);
          const pixel=await native('LICE_GetPixel',bitmap,7,7);
          same([+status,w,h,+empty,+restored,pixel],expected,'empty and rebuilt dimensions and data');
          check(empty&&restored&&pixel===0xffcc2266,'observed storage release and redraw');
          return {w,h,empty,restored,pixel};
        } finally { await native('LICE__Destroy',bitmap); }
      });
  }

  await probe('windows-audit-polygon-degenerate-count',['LICE_FillConvexPolygon'],
    'Matches SDK no-op behavior for signed counts below three and null coordinate pointers.',async sdk=>{
      const expected=Number(await reference('probe-audit-graphics-edge polygon'));
      const bitmap=await native('LICE_CreateBitmap',0,32,16);
      try {
        await native('LICE_Clear',bitmap,0xff102030);
        const counts=[-2147483648,-1,0,1,2];
        for(const count of counts) await sdk('LICE_FillConvexPolygon',bitmap,null,null,count,0xffdc9118,1,0);
        const pixels=(await native('LICE__GetBits',bitmap)).pixels;
        same(bitmapDigest(pixels),expected,'unchanged C++ raster for degenerate counts');
        check(pixels.every(pixel=>pixel===0xff102030),'no pixel written');
        return {counts,digest:expected};
      } finally { await native('LICE__Destroy',bitmap); }
    });

  await probe('windows-audit-thick-line-visible-span',['LICE_ThickFLine'],
    'Draws a wide stroke near the bitmap edge using its visible axis-aligned span.',async sdk=>{
      const expected=Number(await reference('probe-audit-graphics-edge thick'));
      const bitmap=await native('LICE_CreateBitmap',0,2048,16);
      try {
        await native('LICE_Clear',bitmap,0xff102030);
        await sdk('LICE_ThickFLine',bitmap,-10000,7.5,3,7.5,0xffdc9118,1,0,32768);
        const pixels=await native('method',bitmap,'ReadPixels',0,0,32,16);
        check(pixels.includes(0xff102030)&&pixels.includes(0xffdc9118),'native pixels reflect clipping and stroke');
        same(bitmapDigest(pixels),expected,'visible stroke matches C++');
        return {width:32768,digest:expected};
      } finally { await native('LICE__Destroy',bitmap); }
    });

  for(const variant of ['horizontal','vertical','horizontal-edge','vertical-edge','horizontal-add','vertical-scaled','partial-edge-guard',
    'clip-left','clip-right','clip-both','clip-scaled','partial-clipped-guard']) await probe(
    'windows-audit-saturated-axis-stroke-'+variant,['LICE_ThickFLine'],
    'Checks full coverage across a saturated axis-aligned stroke and preserves the off-center work guard.',async (sdk,mode,record)=>{
      const scaled=variant==='vertical-scaled'||variant==='clip-scaled';
      const vertical=scaled||variant==='clip-both'||variant.startsWith('vertical');
      const limited=variant.startsWith('partial-'), add=scaled||variant==='clip-right'||variant==='horizontal-add'||variant==='vertical';
      const length=4128,cross=2048,background=0xff102030;
      const expected=limited?null:(await reference('probe-audit-wide-axis-stroke '+variant)).trim().split(/\s+/).map(Number);
      if(!limited) check(expected.length===6 && expected[1]>0,'native SDK drew across the bitmap');
      const divisor=scaled?2:1;
      const bitmap=await native('LICE_CreateBitmap',scaled?1:0,(vertical?cross:length)/divisor,(vertical?length:cross)/divisor);
      try {
        if(scaled) same(await native('method',bitmap,'SetDrawingScale',512),512,'destination scale');
        await native('LICE_Clear',bitmap,background);
        const center={'horizontal-edge':.25,'vertical-edge':.25,'horizontal-add':2046.5,
          'vertical-scaled':2046.5,vertical:1024.25,'partial-edge-guard':.25,'partial-clipped-guard':.25,
          'clip-left':.25,'clip-right':2046.5,'clip-both':.25,'clip-scaled':2046.5}[variant]??1023.5;
        const [start,end]=({'clip-left':[-34.25,4119.5],'clip-right':[8.5,length-1],
          'clip-both':[4241.25,-5.5],'clip-scaled':[4241.25,8.5],'partial-clipped-guard':[-34.25,4119.5]})[variant]
          ?? (vertical?[4119.5,8.5]:[8.5,4119.5]);
        const points=(vertical?[center,start,center,end]:[start,center,end,center]).map(value=>value/divisor);
        const flags=add?(variant==='vertical'?1:0x10001):0;
        const args=[bitmap,...points,variant==='vertical'?0xffd08040:0x80d08040,add?.5:1,flags,limited?4094:8193];
        if(limited) {
          const error=await sdk('LICE_ThickFLine',...args).then(()=>null,error=>error);
          check(error?.code==='INVALID_ARGUMENT' && error.message.includes('work budget'),'off-center work budget retained');
          record('LICE_ThickFLine',args,error.code);
        } else await sdk('LICE_ThickFLine',...args);
        const stripes=[];
        for (const row of [0,cross/2,cross-1]) {
          const pixels=await native('method',bitmap,'ReadPixels',vertical?row:0,vertical?0:row,vertical?1:length,vertical?length:1);
          stripes.push(bitmapDigest(pixels),pixels.filter(color=>color!==background).length);
        }
        if(limited) {
          check([1,3,5].every(i=>stripes[i]===0),'rejected stroke left the destination untouched');
          return {limited:true};
        }
        same(stripes,expected,'first, middle and last pixel stripes match the C++ SDK');
        return {orientation:variant,length,cross,painted:[stripes[1],stripes[3],stripes[5]],digests:[stripes[0],stripes[2],stripes[4]]};
      } finally { await native('LICE__Destroy',bitmap); }
    });

  for(const variant of ['shallow','steep','reverse-add','partial-guard','clip-left','clip-right','clip-top','clip-bottom',
    'clip-corner','clip-two-ends','clip-two-corners','axis-change','axis-change-steep']) await probe(
    'windows-audit-saturated-diagonal-'+variant,['LICE_ThickFLine'],
    'Compares saturated diagonal strokes against five native pixel stripes.',async(sdk,_mode,record)=>{
      const steep=variant==='steep'||variant==='clip-bottom'||variant==='axis-change-steep';
      const add=variant==='reverse-add'||variant==='clip-right'||variant==='clip-two-ends'||variant==='axis-change-steep';
      const guard=variant.endsWith('-guard');
      const pointsByClip={
        'clip-left':[-10.25,1380.25,2311.5,3011.5],
        'clip-right':[2390.5,3011.5,4.5,1380.25],
        'clip-top':[4.5,-5.5,2311.5,1200.25],
        'clip-bottom':[2011.5,4.5,380.25,2382.5],
        'clip-corner':[-20,-35,2311.5,1100.25],
        'clip-two-ends':[2430.75,3080.25,-120.5,1020.75],
        'clip-two-corners':[-4000,-20,6500,4120],
        'axis-change':[0,.25,2320,2320.24],
        'axis-change-steep':[2320.24,2320,.25,0],
        'partial-guard':[4.5,.25,2311.5,1600.5]
      };
      const length=2320,cross=4099,background=0xff102030;
      const expected=guard?null:(await reference('probe-audit-wide-diagonal-stroke '+variant)).trim().split(/\s+/).map(Number);
      if(!guard) check(expected.length===10 && expected[1]>0 && [3,5,7,9].every(i=>expected[i]===expected[1]),
        'native stroke spans every visible band');
      const bitmap=await native('LICE_CreateBitmap',0,steep?cross:length,steep?length:cross);
      try {
        await native('LICE_Clear',bitmap,background);
        const points=pointsByClip[variant]??(steep?[2011.5,4.5,380.25,2311.5]:add?[2311.5,3011.5,4.5,1380.25]:
          [4.5,1380.25,2311.5,3011.5]);
        const args=[bitmap,...points,0x80d08040,add?.5:1,add?0x10001:0,variant==='partial-guard'?7400:2*cross+4];
        if(guard) {
          const error=await sdk('LICE_ThickFLine',...args).then(()=>null,e=>e);
          check(error?.code==='INVALID_ARGUMENT' && error.message.includes('work budget'),'retain the partial-coverage work budget');
          record('LICE_ThickFLine',args,error.code);
        } else await sdk('LICE_ThickFLine',...args);
        const stripes=[];
        for(const stripe of [0,1,Math.floor(cross/2),cross-2,cross-1]) {
          const pixels=await native('method',bitmap,'ReadPixels',steep?stripe:0,steep?0:stripe,steep?1:length,steep?length:1);
          stripes.push(bitmapDigest(pixels),pixels.filter(color=>color!==background).length);
        }
        if(guard) check([1,3,5,7,9].every(index=>stripes[index]===0),'rejected diagonal left the sampled pixels unchanged');
        else same(stripes,expected,'all sampled stripes match native SDK pixels');
        return {variant,painted:stripes.filter((_,i)=>i%2)};
      } finally {await native('LICE__Destroy',bitmap);}
    });

  await probe('windows-audit-thick-diagonal-clip',['LICE_ThickFLine'],
    'Matches a clipped diagonal 32,768-pixel stroke rather than estimating the full canvas width.',async sdk=>{
      const expected=Number(await reference('probe-audit-graphics-edge diagonal'));
      const bitmap=await native('LICE_CreateBitmap',0,2048,16);
      try {
        await native('LICE_Clear',bitmap,0xff102030);
        await sdk('LICE_ThickFLine',bitmap,-10000,-1000,3,4,0xffdc9118,1,0,32768);
        const pixels=await native('method',bitmap,'ReadPixels',0,0,32,16);
        check(pixels.includes(0xff102030)&&pixels.includes(0xffdc9118),'stroke was clipped and drawn');
        same(bitmapDigest(pixels),expected,'native diagonal raster');
        return {width:32768,digest:expected};
      } finally { await native('LICE__Destroy',bitmap); }
    });

  await probe('windows-audit-thick-vertical-wide-row',['LICE_ThickFLine'],
    'Compares a thick vertical line with a large physical row stride.',async sdk=>{
      const width=131072;
      const expected=Number(await reference('probe-audit-graphics-edge vertical-wide'));
      const bitmap=await native('LICE_CreateBitmap',0,width,8);
      try {
        await native('LICE_Clear',bitmap,0xff102030);
        await sdk('LICE_ThickFLine',bitmap,4,1,4,6,0xffdc9118,1,0,32768);
        const pixels=await native('method',bitmap,'ReadPixels',0,0,32,8);
        check(pixels.includes(0xff102030)&&pixels.includes(0xffdc9118),'raster visibly changed');
        same(bitmapDigest(pixels),expected,'SDK raster matches');
        return {width,digest:expected};
      } finally { await native('LICE__Destroy',bitmap); }
    });

  await probe('windows-audit-polygon-edge-suffix',['LICE_FillConvexPolygon'],
    'Compares an 18,000-vertex polygon with 1,401 distinct Y levels.',async sdk=>{
      const expected=Number(await reference('probe-audit-wide-sampling polygon-suffix'));
      const count=18000,bytes=count*4;
      const buffer=await native('realloc_cmd_register_buf',null,bytes*2);
      const dest=await native('LICE_CreateBitmap',0,32,16);
      try {
        const chunk=new DataView(new ArrayBuffer(4000));
        for(let axis=0;axis<2;++axis) for(let i=0;i<count;i+=1000) {
          for(let j=0;j<1000;++j) {
            const v=i+j;
            chunk.setInt32(j*4,axis?Math.max(0,v-16599):v<16600?3+v%2*21:16,true);
          }
          await native('method',buffer,'WriteBytes',axis*bytes+i*4,Array.from(new Uint8Array(chunk.buffer)));
        }
        await native('LICE_Clear',dest,0xff102030);
        await sdk('LICE_FillConvexPolygon',dest,{buffer,offset:0},{buffer,offset:bytes},count,0xffdc9118,1,0);
        const pixels=(await native('LICE__GetBits',dest)).pixels;
        check(pixels.includes(0xffdc9118),'polygon draws in the clip');
        same(bitmapDigest(pixels),expected,'SDK raster matches');
        return {count,levels:1401,digest:expected};
      } finally {
        await reaper.native.release(buffer);
        await native('LICE__Destroy',dest);
      }
    });

  await probe('windows-audit-polygon-repeated-vertices',['LICE_FillConvexPolygon'],
    'Compares raster output after removing only exact duplicates from a large coordinate buffer.',async sdk=>{
      const expected=Number(await reference('probe-audit-wide-sampling polygon-repeated'));
      const count=32768,axisBytes=count*4;
      const buffer=await native('realloc_cmd_register_buf',null,axisBytes*2);
      const dest=await native('LICE_CreateBitmap',0,32,16);
      try {
        const chunk=new DataView(new ArrayBuffer(16384));
        for(let axis=0;axis<2;++axis) for(let i=0;i<count;i+=4096) {
          for(let j=0;j<4096;++j) chunk.setInt32(j*4,axis?(i+j)>>4:4+(j%2)*18,true);
          await native('method',buffer,'WriteBytes',axis*axisBytes+i*4,Array.from(new Uint8Array(chunk.buffer)));
        }
        await native('LICE_Clear',dest,0xff102030);
        await sdk('LICE_FillConvexPolygon',dest,{buffer,offset:0},{buffer,offset:axisBytes},count,0xffdc9118,1,0);
        const pixels=(await native('LICE__GetBits',dest)).pixels;
        check(pixels.includes(0xffdc9118),'polygon actually fills pixels');
        same(bitmapDigest(pixels),expected,'SDK raster after repeated vertices');
        return {input:count,unique:4096,digest:expected};
      } finally {
        await reaper.native.release(buffer);
        await native('LICE__Destroy',dest);
      }
    });

  await probe('windows-audit-polygon-budget-buffer',['LICE_FillConvexPolygon'],
    'Compares a managed coordinate range that exceeds the previous vertex count limit.',async sdk=>{
      const expected=Number(await reference('probe-audit-wide-sampling polygon-budget'));
      const count=532480,axisBytes=count*4;
      const buffer=await native('realloc_cmd_register_buf',null,axisBytes*2);
      const dest=await native('LICE_CreateBitmap',0,32,16);
      try {
        const chunk=new DataView(new ArrayBuffer(16384));
        for(let axis=0;axis<2;++axis) for(let i=0;i<count;i+=4096) {
          for(let j=0;j<4096;++j) chunk.setInt32(j*4,axis?Math.min((i+j)>>7,63):4+(j%2)*18,true);
          await native('method',buffer,'WriteBytes',axis*axisBytes+i*4,Array.from(new Uint8Array(chunk.buffer)));
        }
        await native('LICE_Clear',dest,0xff102030);
        await sdk('LICE_FillConvexPolygon',dest,{buffer,offset:0},{buffer,offset:axisBytes},count,0xffdc9118,1,0);
        const pixels=(await native('LICE__GetBits',dest)).pixels;
        check(pixels.includes(0xffdc9118),'host draws the polygon');
        same(bitmapDigest(pixels),expected,'C++ raster');
        return {count,digest:expected};
      } finally {
        await reaper.native.release(buffer);
        await native('LICE__Destroy',dest);
      }
    });

  await probe('windows-audit-polygon-larger-buffer',['LICE_FillConvexPolygon'],
    'Exercises the increased count limit with two managed coordinate ranges.',async sdk=>{
      const expected=Number(await reference('probe-audit-wide-sampling polygon-larger'));
      const count=270336,axisBytes=count*4;
      const buffer=await native('realloc_cmd_register_buf',null,axisBytes*2);
      const dest=await native('LICE_CreateBitmap',0,32,16);
      try {
        const chunk=new DataView(new ArrayBuffer(16384));
        for(let axis=0;axis<2;++axis) for(let i=0;i<count;i+=4096) {
          for(let j=0;j<4096;++j) chunk.setInt32(j*4,axis?Math.min((i+j)>>7,63):4+(j%2)*18,true);
          await native('method',buffer,'WriteBytes',axis*axisBytes+i*4,Array.from(new Uint8Array(chunk.buffer)));
        }
        await native('LICE_Clear',dest,0xff102030);
        await sdk('LICE_FillConvexPolygon',dest,{buffer,offset:0},{buffer,offset:axisBytes},count,0xffdc9118,1,0);
        const pixels=(await native('LICE__GetBits',dest)).pixels;
        check(pixels.includes(0xffdc9118),'native mode actually fills pixels');
        same(bitmapDigest(pixels),expected,'native polygon raster');
        return {count,digest:expected};
      } finally {
        await reaper.native.release(buffer);
        await native('LICE__Destroy',dest);
      }
    });

  await probe('windows-audit-thick-far-endpoints',['LICE_ThickFLine'],
    'Compares clipping of far double endpoints with both line raster paths.',async sdk=>{
      const dest=await native('LICE_CreateBitmap',0,32,16);
      const verified=[];
      try {
        for(const width of [1,3]) {
          const expected=Number(await reference('probe-audit-graphics-edge '+(width===1?'far-thin':'far-wide')));
          await native('LICE_Clear',dest,0xff102030);
          await sdk('LICE_ThickFLine',dest,-16000000,4,16000000,4,0xffdc9118,1,0,width);
          const pixels=(await native('LICE__GetBits',dest)).pixels;
          check(pixels.some(pixel=>pixel!==0xff102030),'line actually drawn');
          same(bitmapDigest(pixels),expected,'native clipped pixels');
          verified.push({width,digest:expected});
        }
        return verified;
      } finally { await native('LICE__Destroy',dest); }
    });

  await probe('windows-audit-thick-corner-clip',['LICE_ThickFLine'],
    'Compares a wide diagonal whose actual clip is much smaller than its axis projections.',async sdk=>{
      const expected=Number(await reference('probe-audit-graphics-edge corner-clip'));
      const dest=await native('LICE_CreateBitmap',0,2048,2048);
      try {
        await native('LICE_Clear',dest,0xff102030);
        await sdk('LICE_ThickFLine',dest,-10000,10005,10005,-10000,0xffdc9118,1,0,16384);
        const pixels=await native('method',dest,'ReadPixels',0,0,32,16);
        check(pixels.includes(0xffdc9118)&&pixels.includes(0xff102030),'corner stroke drawn and clipped');
        same(bitmapDigest(pixels),expected,'native clip raster');
        return {width:16384,digest:expected};
      } finally { await native('LICE__Destroy',dest); }
    });

  await probe('windows-audit-wide-polygon-flat',['LICE_FillConvexPolygon'],
    'Draws 20,000 vertices with two scanlines from a managed coordinate buffer.',async sdk=>{
      const expected=Number(await reference('probe-audit-wide-sampling polygon'));
      const count=20000, axisBytes=count*4;
      const buffer=await native('realloc_cmd_register_buf',null,axisBytes*2);
      const dst=await native('LICE_CreateBitmap',0,32,16);
      try {
        const chunk=new DataView(new ArrayBuffer(4000));
        for(let axis=0;axis<2;++axis) for(let i=0;i<count;i+=1000) {
          for(let j=0;j<1000;++j) chunk.setInt32(j*4,axis?(i+j<count/2?3:13):2+(i+j)%20,true);
          await native('method',buffer,'WriteBytes',axis*axisBytes+i*4,Array.from(new Uint8Array(chunk.buffer)));
        }
        await native('LICE_Clear',dst,0xff102030);
        await sdk('LICE_FillConvexPolygon',dst,{buffer,offset:0},{buffer,offset:axisBytes},count,0xffdc9118,1,0);
        const pixels=(await native('LICE__GetBits',dst)).pixels;
        check(pixels.some(value=>value===0xffdc9118),'polygon affects the raster');
        same(bitmapDigest(pixels),expected,'matching native 20,000-vertex raster');
        return {count,levels:2,digest:expected};
      } finally {
        await reaper.native.release(buffer);
        await native('LICE__Destroy',dst);
      }
    });

  for (const variant of ['dense-rows','hull-single','hull-paired','hull-range-limit','hull-clipping-limit',
    'hull-half','hull-fractional','hull-double','hull-scaled-range-limit']) await probe(
    'windows-audit-polygon-'+variant,['LICE_FillConvexPolygon'],
    variant.endsWith('range-limit')?'Rejects out-of-range coordinates before simplifying the hull.':
      variant==='hull-clipping-limit'?'Rejects a hull edge whose advance to the first visible row exceeds signed arithmetic.':
      'Compares C++ SDK pixels for 20,000 vertices spread across many scanlines.',async (sdk,mode,record)=>{
      const dense=variant==='dense-rows', paired=variant==='hull-paired'||variant==='hull-double';
      const scale={'hull-half':128,'hull-fractional':384,'hull-double':512,'hull-scaled-range-limit':512}[variant]||0;
      const clipping=variant==='hull-clipping-limit', limited=clipping||variant.endsWith('range-limit');
      const expected=limited?0:Number(await reference('probe-audit-wide-sampling polygon-'+variant));
      if(!limited) check(expected>0,'C++ SDK bitmap digest');
      const count=20000,axisBytes=count*4;
      const buffer=await native('realloc_cmd_register_buf',null,axisBytes*2);
      const dst=await native('LICE_CreateBitmap',scale?1:0,32,16);
      try {
        if(scale) same(await native('method',dst,'SetDrawingScale',scale),scale,'destination scale');
        const chunk=new DataView(new ArrayBuffer(4000));
        for(let axis=0;axis<2;++axis) for(let i=0;i<count;i+=1000) {
          for(let j=0;j<1000;++j) {
            const v=i+j,row=Math.floor(v/(dense?10:paired?2:1));
            const x=dense?4+Math.floor(Math.min(row,32)/4)+v%10*2:
              v%2?27-Math.floor(Math.min(row,64)/8):2+Math.floor(Math.min(row,32)/4);
            const y=clipping?(v===0?-1000000:v+1):row*(limited?(scale?32:128):1)-8;
            chunk.setInt32(j*4,axis?y:clipping&&v===0?-40000:x,true);
          }
          await native('method',buffer,'WriteBytes',axis*axisBytes+i*4,Array.from(new Uint8Array(chunk.buffer)));
        }
        await native('LICE_Clear',dst,0xff102030);
        const args=[dst,{buffer,offset:0},{buffer,offset:axisBytes},count,0xffdc9118,paired?.5:1,0];
        if(!limited) await sdk('LICE_FillConvexPolygon',...args);
        else {
          const error=await sdk('LICE_FillConvexPolygon',...args).then(()=>null,e=>e);
          const reason=clipping?'WDL clipping arithmetic':'edge-search work limit';
          check(error?.code==='INVALID_ARGUMENT' && error.message.includes(reason),'arithmetic or work limit retained');
          record('LICE_FillConvexPolygon',args,error.code);
        }
        const pixels=scale?await native('method',dst,'ReadPixels',0,0,32*scale/256,16*scale/256)
          :(await native('LICE__GetBits',dst)).pixels;
        if(limited) {
          check(pixels.every(pixel=>pixel===0xff102030),'destination was not changed');
          return {vertices:count,rows:count,limited:clipping?'clipping':'range'};
        }
        const painted=pixels.filter(pixel=>pixel!==0xff102030).length;
        check(painted>0 && painted<pixels.length,'polygon visibly fills a clipped region');
        same(bitmapDigest(pixels),expected,'same C++ SDK raster');
        return {vertices:count,rows:dense?2000:paired?10000:20000,painted,digest:expected};
      } finally {
        await reaper.native.release(buffer);
        await native('LICE__Destroy',dst);
      }
    });

  await probe('windows-audit-wide-reversed-sampling',['LICE_ScaledBlit'],
    'Compares negative source and destination extents with a source origin above 32,767.',async sdk=>{
      const expected=(await reference('probe-audit-wide-sampling reversed')).trim().split(/\s+/).map(Number);
      const src=await native('LICE_CreateBitmap',0,40128,2);
      const dst=await native('LICE_CreateBitmap',0,32,2);
      try {
        await native('LICE_Clear',src,0xff102030);
        await native('LICE_FillRect',src,40000,0,32,2,0xff336699,1,0);
        await native('LICE_FillRect',src,40032,0,32,2,0xff993366,1,0);
        const hashes=[];
        for(const [x,width,sourceX,sourceWidth] of [[0,32,40064,-64],[32,-32,40000,64]]) {
          await native('LICE_Clear',dst,0xff001122);
          await sdk('LICE_ScaledBlit',dst,src,x,0,width,2,sourceX,0,sourceWidth,2,1,0);
          const pixels=(await native('LICE__GetBits',dst)).pixels;
          check(pixels.includes(0xff336699)&&pixels.includes(0xff993366),'both bands in the reversed raster');
          hashes.push(bitmapDigest(pixels));
        }
        same(hashes,expected,'native output for both flips');
        return {x:40000,hashes};
      } finally {
        await native('LICE__Destroy',dst);
        await native('LICE__Destroy',src);
      }
    });

  await probe('windows-audit-wide-clipped-source',['LICE_ScaledBlit'],
    'Matches a forward SDK blit when a 40,064-pixel source span is clipped to 32 destination pixels.',async sdk=>{
      const expected=Number(await reference('probe-audit-wide-sampling clipped'));
      const src=await native('LICE_CreateBitmap',0,40128,2),dst=await native('LICE_CreateBitmap',0,32,2);
      try {
        await native('LICE_Clear',src,0xff102030);
        await native('LICE_FillRect',src,40000,0,32,2,0xff336699,1,0);
        await native('LICE_FillRect',src,40032,0,32,2,0xff993366,1,0);
        await native('LICE_Clear',dst,0xff001122);
        await sdk('LICE_ScaledBlit',dst,src,-20000,0,20032,2,0,0,40064,2,1,0);
        const pixels=(await native('LICE__GetBits',dst)).pixels;
        check(pixels.includes(0xff336699)&&pixels.includes(0xff993366),'sampled real far-right source bands');
        same(bitmapDigest(pixels),expected,'native clipped source pixels');
        return {sourceWidth:40064,visibleWidth:32,digest:expected};
      } finally {
        await native('LICE__Destroy',dst);
        await native('LICE__Destroy',src);
      }
    });

  for(const [kind,api] of [['clipped-reverse','LICE_ScaledBlit'],['margin-wide-source','WDL_VirtualWnd_ScaledBlitBG']]) {
    await probe(`windows-audit-${kind}`,[api],
      'Compares a small visible clip of a source wider than the native fixed-point span.',async sdk=>{
        const expected=Number(await reference(`probe-audit-wide-sampling ${kind}`));
        const src=await native('LICE_CreateBitmap',0,40128,kind==='clipped-reverse'?2:8);
        const dst=await native('LICE_CreateBitmap',0,32,2);
        try {
          await native('LICE_Clear',src,0xff102030);
          await native('LICE_Clear',dst,0xff001122);
          if(kind==='clipped-reverse') {
            await native('LICE_FillRect',src,0,0,32,2,0xff336699,1,0);
            await native('LICE_FillRect',src,32,0,40,2,0xff993366,1,0);
            await sdk(api,dst,src,-20000,0,20032,2,40064,0,-40064,2,1,0);
          } else {
            await native('LICE_FillRect',src,39600,0,432,8,0xff336699,1,0);
            await native('LICE_FillRect',src,40032,0,96,8,0xff993366,1,0);
            await sdk(api,dst,{bitmap:src,margins:[3,1,3,1]},-20000,0,20064,2,0,0,32,2,1,0);
          }
          const pixels=(await native('LICE__GetBits',dst)).pixels;
          check(pixels.some(pixel=>pixel===0xff336699||pixel===0xff993366),'native source colors were rendered');
          same(bitmapDigest(pixels),expected,'actual native sampling under a wide source clip');
          return {sourceWidth:40128,visibleWidth:32,digest:expected};
        } finally {
          await native('LICE__Destroy',dst);
          await native('LICE__Destroy',src);
        }
      });
  }

  await probe('windows-audit-scaled-negative-source',['LICE_ScaledBlit'],
    'Compares large negative source origins after forward clipping.',async sdk=>{
      const expected=Number(await reference('probe-audit-wide-sampling clipped-negative'));
      const src=await native('LICE_CreateBitmap',0,40128,2),dst=await native('LICE_CreateBitmap',0,32,2);
      try {
        await native('LICE_FillRect',src,0,0,32,2,0xff336699,1,0);
        await native('LICE_FillRect',src,32,0,32,2,0xff993366,1,0);
        await native('LICE_Clear',dst,0xff001122);
        await sdk('LICE_ScaledBlit',dst,src,-20000,0,20032,2,-40000,0,40064,2,1,0);
        const pixels=(await native('LICE__GetBits',dst)).pixels;
        check(pixels.includes(0xff336699)&&pixels.includes(0xff993366),'both in-bounds source colors were drawn');
        same(bitmapDigest(pixels),expected,'native negative-origin sampling');
        return {sourceX:-40000,digest:expected};
      } finally {
        await native('LICE__Destroy',dst);
        await native('LICE__Destroy',src);
      }
    });

  await probe('windows-audit-scaled-reverse-edge',['LICE_ScaledBlit'],
    'Compares reverse clipping when the sampled span crosses the start of the source.',async sdk=>{
      const expected=Number(await reference('probe-audit-wide-sampling reverse-edge'));
      const src=await native('LICE_CreateBitmap',0,40128,2),dst=await native('LICE_CreateBitmap',0,32,2);
      try {
        await native('LICE_FillRect',src,0,0,24,2,0xff336699,1,0);
        await native('LICE_FillRect',src,24,0,32,2,0xff993366,1,0);
        await native('LICE_Clear',dst,0xff001122);
        await sdk('LICE_ScaledBlit',dst,src,-20000,0,20064,2,40048,0,-40128,2,1,0);
        const pixels=(await native('LICE__GetBits',dst)).pixels;
        check(pixels.includes(0xff336699)&&pixels.includes(0xff993366)&&pixels.includes(0xff001122),
          'draws both source colors and preserves pixels beyond the source edge');
        same(bitmapDigest(pixels),expected,'actual reverse-edge sampling');
        return {sourceEnd:-80,digest:expected};
      } finally {
        await native('LICE__Destroy',dst);
        await native('LICE__Destroy',src);
      }
    });

  await probe('windows-audit-background-advisory-wide',['WDL_VirtualWnd_ScaledBlitBG'],
    'Compares native exterior margins with a different advisory DPI on an owned system bitmap.',async sdk=>{
      const [,expected]=(await reference('probe-audit-wide-sampling margin-advisory')).trim().split(/\s+/).map(Number);
      const src=await native('LICE_CreateBitmap',0,40128,8),dst=await native('LICE_CreateBitmap',1,32,4);
      try {
        await native('LICE_Clear',src,0xff336699);
        await native('LICE_FillRect',src,0,1,40128,1,0xffeeaa11,1,0);
        await native('LICE_FillRect',src,0,6,40128,1,0xff224466,1,0);
        await native('LICE_Clear',dst,0xff001122);
        same(await native('method',dst,'SetAdvisoryScaling',384),384,'host advisory scaling applied');
        await sdk('WDL_VirtualWnd_ScaledBlitBG',dst,{bitmap:src,margins:[3,2,3,2],outside:[2,2,2,2]},-20000,1,20064,2,0,1,32,2,1,0);
        const pixels=(await native('LICE__GetBits',dst)).pixels;
        check(pixels.includes(0xffeeaa11)&&pixels.includes(0xff224466),'both exterior regions draw at 1.5×');
        same(bitmapDigest(pixels),expected,'native advisory-DPI raster');
        same(await native('method',dst,'SetAdvisoryScaling',256),0,'host restores default advisory scale');
        return {dpi:384,digest:expected};
      } finally {
        await native('LICE__Destroy',dst);
        await native('LICE__Destroy',src);
      }
    });

  await probe('windows-audit-background-outside-wide',['WDL_VirtualWnd_ScaledBlitBG'],
    'Compares real pixels in a wide clipped background with exterior margins.',async sdk=>{
      const [,expected]=(await reference('probe-audit-wide-sampling margin-outside-wide')).trim().split(/\s+/).map(Number);
      const src=await native('LICE_CreateBitmap',0,40128,8),dst=await native('LICE_CreateBitmap',0,32,4);
      try {
        await native('LICE_Clear',src,0xff336699);
        await native('LICE_FillRect',src,0,1,40128,1,0xffeeaa11,1,0);
        await native('LICE_FillRect',src,0,6,40128,1,0xff224466,1,0);
        await native('LICE_Clear',dst,0xff001122);
        await sdk('WDL_VirtualWnd_ScaledBlitBG',dst,{bitmap:src,margins:[3,2,3,2],outside:[2,2,2,2]},-20000,1,20064,2,0,1,32,2,1,0);
        const pixels=(await native('LICE__GetBits',dst)).pixels;
        check(pixels.includes(0xffeeaa11)&&pixels.includes(0xff224466),'top and bottom exterior pixels drawn');
        same(bitmapDigest(pixels),expected,'native exterior and interior drawing');
        return {sourceWidth:40128,clipWidth:32,digest:expected};
      } finally {
        await native('LICE__Destroy',dst);
        await native('LICE__Destroy',src);
      }
    });

  await probe('windows-audit-wide-margin-background',['WDL_VirtualWnd_ScaledBlitBG'],
    'Compares clipped nine-slice background output for a 40,000-pixel destination.',async sdk=>{
      const expected=Number(await reference('probe-audit-wide-sampling margins'));
      const src=await native('LICE_CreateBitmap',0,64,8);
      const dst=await native('LICE_CreateBitmap',0,32,2);
      try {
        await native('LICE_Clear',src,0xff336699);
        await native('LICE_FillRect',src,61,0,3,8,0xff993366,1,0);
        await native('LICE_Clear',dst,0xff001122);
        await sdk('WDL_VirtualWnd_ScaledBlitBG',dst,{bitmap:src,margins:[3,2,3,2]},-39968,0,40000,2,0,0,32,2,1,0);
        const pixels=(await native('LICE__GetBits',dst)).pixels;
        check(pixels.some(pixel=>pixel!==0xff001122),'host actually drew within the clip');
        same(bitmapDigest(pixels),expected,'native margin layout and pixels');
        return {destination:40000,clip:32,digest:expected};
      } finally {
        await native('LICE__Destroy',dst);
        await native('LICE__Destroy',src);
      }
    });

  await probe('windows-audit-wide-scaled-sampling',['LICE_ScaledBlit','WDL_VirtualWnd_ScaledBlitBG'],
    'Matches real scaling from a source origin above 32,767 against C++ pixels.',async sdk=>{
      const expected=(await reference('probe-audit-wide-sampling compare')).trim().split(/\s+/).map(Number);
      const src=await native('LICE_CreateBitmap',0,40128,2);
      const dst=await native('LICE_CreateBitmap',0,32,2);
      try {
        await native('LICE_Clear',src,0xff102030);
        await native('LICE_FillRect',src,40000,0,32,2,0xff336699,1,0);
        await native('LICE_FillRect',src,40032,0,32,2,0xff993366,1,0);
        const clear=()=>native('LICE_Clear',dst,0xff001122);
        const pixels=async()=> (await native('LICE__GetBits',dst)).pixels;
        await clear();
        await sdk('LICE_ScaledBlit',dst,src,0,0,32,2,40000,0,64,2,1,0);
        const scaled=await pixels();
        check(scaled[0]!==scaled[31] && !scaled.includes(0xff001122),'both native source bands were sampled');
        await clear();
        await sdk('WDL_VirtualWnd_ScaledBlitBG',dst,src,-20000,0,20064,2,0,0,32,2,1,0);
        same([bitmapDigest(scaled),bitmapDigest(await pixels())],expected,'identical C++ sampling');
        return {sourceOrigin:40000,sourceWidth:64,destinationWidth:32,digests:expected};
      } finally {
        await native('LICE__Destroy',dst);
        await native('LICE__Destroy',src);
      }
    });

  for(const [kind,api] of [['create','LICE_CreateBitmap'],['resize','LICE__resize']]) {
    await probe('windows-audit-system-bitmap-'+kind,[api],
      'Compares creation or growth of an actual 208 MiB system bitmap against C++.',async sdk=>{
        const expected=(await reference('probe-audit-large-bitmap system-'+kind)).trim().split(/\s+/).map(Number);
        const height=6656;
        same(expected,[8192,height,8192,0xff346712],'native system allocation and final pixel');
        const bitmap=kind==='create'?await sdk(api,1,8192,height):await native('LICE_CreateBitmap',1,8,8);
        try {
          if(kind==='resize') same(await sdk(api,bitmap,8192,height),true,'system bitmap resized');
          check((await native('LICE__GetDC',bitmap))?.handle,'actual system drawing context');
          await native('LICE_PutPixel',bitmap,8191,height-1,0xff346712,1,0);
          const metrics=[];
          for(const query of ['LICE__GetWidth','LICE__GetHeight','LICE__GetRowSpan']) metrics.push(await native(query,bitmap));
          metrics.push(await native('LICE_GetPixel',bitmap,8191,height-1));
          same(metrics,expected,'native size, stride, and last pixel');
          return {width:metrics[0],height:metrics[1],stride:metrics[2],bytes:metrics[1]*metrics[2]*4};
        } finally { await native('LICE__Destroy',bitmap); }
      });
    await probe('windows-audit-authorized-bitmap-'+kind,[api],
      'Compares native backing storage above 64 MiB and verifies that releasing it permits reuse.',async sdk=>{
        const expected=(await reference('probe-audit-large-bitmap '+kind)).trim().split(/\s+/).map(Number);
        check(expected.length===4 && expected[2]*expected[1]*4>64*1024*1024,'C++ allocated storage above the old budget');
        const bitmap=kind==='create' ? await sdk(api,0,8192,2049) : await native('LICE_CreateBitmap',0,8,8);
        check(bitmap?.handle,'host bitmap was allocated');
        try {
          if(kind==='resize') same(await sdk(api,bitmap,8192,2049),true,'native resize')
          await native('LICE_PutPixel',bitmap,8191,2048,0xff346712,1,0);
          const actual=[];
          for(const query of ['LICE__GetWidth','LICE__GetHeight','LICE__GetRowSpan'])
            actual.push(await native(query,bitmap));
          actual.push(await native('LICE_GetPixel',bitmap,8191,2048));
          same(actual,expected,'physical bitmap metrics and last allocated pixel');
          await native('LICE__resize',bitmap,1,1);
          same(await native('LICE_CreateBitmap',0,8192,6144).then(()=>null,e=>e.code),'HANDLE_LIMIT',
            'shrinking the logical view still reserves backing storage');
          await native('LICE__resize',bitmap,0,0);
          same(await native('LICE__GetBits',bitmap),null,'empty resize frees the backing storage');
          return {width:actual[0],height:actual[1],stride:actual[2],bytes:actual[2]*actual[1]*4,lastPixel:actual[3]};
        } finally { await native('LICE__Destroy',bitmap); }
      });
  }

  await probe('windows-audit-published-comparator',['__mergesort'],
    'Compares the same published native comparator and verifies revocation.',async sdk=>{
      const expected=(await reference('probe-published-comparator register')).trim().split(' ').map(Number);
      same(expected,[2,7,2,8,1,9,0,3],'SDK native descending stable order');
      const comparator={nativeComparator:'sdk-audit-descending'};
      try {
        const result=await sdk('__mergesort',[2,7,1,9,2,8,0,3],4,2,comparator,null);
        same(result.out.base,expected,'stable result from the native comparator');
        same(await reference('probe-published-comparator revoke'),'revoked','native publication revoked');
        same(await sdk('__mergesort',[2,1],2,1,comparator,null).then(()=>null,e=>e.code),'INVALID_HANDLE','revoked comparator');
        return {order:expected,revoked:true};
      } finally { await reference('probe-published-comparator revoke').catch(()=>{}); }
    });

  await probe('windows-audit-published-decoder',['PCM_Source_CreateFromSimple'],
    'Compares PCM source creation and actual decoding with an extension-owned native factory.',async sdk=>{
      const factory={nativeDecoder:'sdk-audit-decoder'};
      const ref=op=>reference('probe-published-decoder '+op);
      const results=[];
      try {
        for (const [kind,file] of [['memory',null],['named',directory+'/source.wav']]) {
          const [length,level]=(await ref(kind)).trim().split(' ').map(Number);
          check(length===1 && level>1.3 && level<1.35,'SDK measured the actual native decoder amplitude');
          const source=await sdk('PCM_Source_CreateFromSimple',factory,file);
          check(source?.handle,'the SDK created a source from the published decoder');
          try {
            same((await native('GetMediaSourceLength',source,null)).returnValue,length,'same source length');
            near(await native('CalculateNormalization',source,2,-6,0,0),level,'same native samples through normalization');
            results.push({kind,length,level});
          } finally { await native('PCM_Source_Destroy',source); }
        }
        same(await ref('revoke'),'revoked','factory withdrawn');
        same(await sdk('PCM_Source_CreateFromSimple',factory,null).then(()=>null,e=>e.code),'INVALID_HANDLE','withdrawn factory rejects new sources');
        return results;
      } finally { await ref('revoke').catch(()=>{}); }
    });

  await probe('windows-audit-sdk-lice-bits-empty',['LICE__GetBits'],
    'Compares the empty snapshot with SDK storage presence after resizing an allocated bitmap.',async sdk=>{
      const rows=[];
      for(const system of [0,1]) {
        for(const [variant,[width,height]] of [[0,5],[7,0],[0,0]].entries()) {
          const [storage,w,h]=await liceReference('empty',system,variant);
          const bitmap=await native('LICE_CreateBitmap',system,7,5);
          try {
            await native('LICE__resize',bitmap,width,height);
            const snapshot=await sdk('LICE__GetBits',bitmap);
            if(storage && w*h===0) same(snapshot,{width:w,height:h,pixels:[]},'no pixels in retained empty storage');
            else if(storage)
              same([snapshot.width,snapshot.height,snapshot.pixels.length],[w,h,w*h],'live bitmap after SDK resize');
            else same(snapshot,null,'SDK no longer exposes bitmap storage');
            rows.push({system,variant,storage:Boolean(storage),width:w,height:h});
          } finally { await native('LICE__Destroy',bitmap); }
        }
      }
      return rows;
    });

  await probe('windows-audit-sdk-lice-dc',['LICE__GetDC'],
    'Verifies drawing through a real system bitmap context and rejects it after owner destruction.',async sdk=>{
      const rows=[];
      for(const system of [0,1]) {
        const bitmap=await native('LICE_CreateBitmap',system,7,5);
        let context,destroyed=false;
        try {
          await native('LICE_Clear',bitmap,0xff102030);
          const expected=await liceReference('dc',system,0);
          context=await sdk('LICE__GetDC',bitmap);
          same(Boolean(context),Boolean(expected[0]),'native context presence');
          if(context) await native('LICE_PutPixel',context,2,3,0xff6688aa,1,0);
          const actual=await native('LICE__GetBits',bitmap);
          same([actual.width,actual.height,actual.pixels.filter(c=>c!==0xff102030).length,bitmapDigest(actual.pixels)],
            expected.slice(1),'write into the context uses the owner pixels');
          await native('LICE__Destroy',bitmap);
          destroyed=true;
          if(context) same(await native('LICE_GetPixel',context,2,3).then(()=>null,error=>error.code),
            'INVALID_HANDLE','borrowed context ends with bitmap');
          rows.push({system,context:Boolean(context),changed:expected[3],staleRejected:Boolean(context)});
        } finally {
          if(!destroyed) await native('LICE__Destroy',bitmap);
          if(context) await reaper.native.release(context);
        }
      }
      return rows;
    });

  await probe('windows-audit-sdk-lice-font',['LICE__SetFromHFont'],
    'Replaces a native font on one LICE handle and compares actual drawing with direct SDK GDI input.',async sdk=>{
      const bitmap=await native('LICE_CreateBitmap',0,96,64);
      const font=await native('LICE_CreateFont');
      const rows=[];
      try {
        for(const [variant,height,weight,italic,flags] of [[0,14,400,false,0],[1,22,700,true,4]]) {
          const expected=await liceReference('font',0,variant);
          await native('LICE_Clear',bitmap,0xff102030);
          await sdk('LICE__SetFromHFont',font,{family:'Arial',height,weight,italic},flags);
          await native('LICE__SetTextColor',font,0xffffffff);
          const result=await native('LICE__DrawText',font,bitmap,'SDK140',6,[2,2,94,62],0);
          const pixels=(await native('LICE__GetBits',bitmap)).pixels;
          const changed=pixels.filter(pixel=>pixel!==0xff102030).length;
          same([result.returnValue??result,96,64,changed,bitmapDigest(pixels)],expected,'actual font pixels and height');
          check(changed>0,'font produced pixels');
          rows.push({height,weight,italic,flags,changed,digest:expected[4]});
        }
        check(rows[0].digest!==rows[1].digest,'replacement changes actual drawing');
        await native('LICE__DestroyFont',font);
        same(await sdk('LICE__SetFromHFont',font,{family:'Arial',height:14},0).then(()=>null,error=>error.code),
          'INVALID_HANDLE','destroyed font cannot be reused');
        return rows;
      } finally {
        await reaper.native.release(font).catch(()=>{});
        await native('LICE__Destroy',bitmap);
      }
    });

  await probe('windows-audit-published-font',['LICE__SetFromHFont'],
    'Compares an extension-owned native font and verifies that the LICE copy survives its release.',async sdk=>{
      const bitmap=await native('LICE_CreateBitmap',0,96,64);
      const font=await native('LICE_CreateFont');
      const published={nativeFont:'sdk-audit-native-font'};
      try {
        const expected=await liceReference('font',0,2);
        check(expected[3]>0,'C++ underlined native font rendered');
        await sdk('LICE__SetFromHFont',font,published,0);
        same(await reference('probe-audit-font-revoke original'),'revoked','original font unpublished and deleted');
        same(await sdk('LICE__SetFromHFont',font,published,0).then(()=>null,e=>e.code),'INVALID_HANDLE','original is no longer available');
        await native('LICE_Clear',bitmap,0xff102030);
        await native('LICE__SetTextColor',font,0xffffffff);
        const result=await native('LICE__DrawText',font,bitmap,'SDK140',6,[2,2,94,62],0);
        const pixels=(await native('LICE__GetBits',bitmap)).pixels;
        const changed=pixels.filter(pixel=>pixel!==0xff102030).length;
        same([result.returnValue??result,96,64,changed,bitmapDigest(pixels)],expected,'same pixel digest after original release');
        return {changed,digest:expected[4],revoked:true};
      } finally {
        await reference('probe-audit-font-revoke cleanup');
        await reaper.native.release(font);
        await native('LICE__Destroy',bitmap);
      }
    });

  await probe('windows-audit-borrowed-font',['LICE__SetFromHFont'],
    'Uses the original native font and releases its publication when replaced.',async sdk=>{
      const bitmap=await native('LICE_CreateBitmap',0,96,64);
      const font=await native('LICE_CreateFont');
      const original={borrowNativeFont:'sdk-audit-native-font'};
      try {
        const expected=await liceReference('font',0,2);
        check(expected[3]>0,'native glyphs rendered');
        await sdk('LICE__SetFromHFont',font,original,0);
        same(await reference('probe-audit-font-revoke check'),'busy','native owner stays live through the borrow');
        await native('LICE_Clear',bitmap,0xff102030);
        await native('LICE__SetTextColor',font,0xffffffff);
        const result=await native('LICE__DrawText',font,bitmap,'SDK140',6,[2,2,94,62],0);
        const pixels=(await native('LICE__GetBits',bitmap)).pixels;
        same([result.returnValue??result,96,64,pixels.filter(p=>p!==0xff102030).length,bitmapDigest(pixels)],expected,'native pixel digest');
        await native('LICE__SetFromHFont',font,{family:'Arial',height:14},0);
        same(await reference('probe-audit-font-revoke check'),'revoked','replacing releases the original');
        same(await sdk('LICE__SetFromHFont',font,original,0).then(()=>null,e=>e.code),'INVALID_HANDLE','withdrawn font');
        return {glyphs:expected[3],digest:expected[4],withdrawn:true};
      } finally {
        await reaper.native.release(font).catch(()=>{});
        await reference('probe-audit-font-revoke cleanup');
        await native('LICE__Destroy',bitmap);
      }
    });

  await probe('windows-audit-font-owned-assignment',['LICE__SetFromHFont'],
    'Compares glyph pixels and checks that original HFONT ownership moves exactly once and is released.',async sdk=>{
      const ref=op=>reference('probe-owned-audit-font '+op);
      const bitmap=await native('LICE_CreateBitmap',0,96,64);
      const font=await native('LICE_CreateFont');
      const offer={takeNativeFont:'sdk-audit-owned-font'};
      try {
        const expected=await liceReference('font',0,2);
        check(expected[3]>0,'native glyphs rendered');
        same(await ref('offer'),'1','native extension transferred this handle');
        same(await sdk('LICE__SetFromHFont',font,offer,0).then(()=>null,e=>e.code),'INVALID_ARGUMENT','ownership flag required');
        await sdk('LICE__SetFromHFont',font,offer,512);
        same(await ref('status'),'1','original is alive during use');
        same(await sdk('LICE__SetFromHFont',font,offer,512).then(()=>null,e=>e.code),'INVALID_HANDLE','offer consumed once');
        await native('LICE_Clear',bitmap,0xff102030);
        await native('LICE__SetTextColor',font,0xffffffff);
        const drawn=await native('LICE__DrawText',font,bitmap,'SDK140',6,[2,2,94,62],0);
        const pixels=(await native('LICE__GetBits',bitmap)).pixels;
        same([drawn.returnValue??drawn,96,64,pixels.filter(p=>p!==0xff102030).length,bitmapDigest(pixels)],expected,'real original glyph pixels');
        await native('LICE__SetFromHFont',font,{family:'Arial',height:14},0);
        same(await ref('status'),'0','replacing releases the original Windows GDI font');
        same(await ref('offer'),'1','next independent offer');
        await sdk('LICE__SetFromHFont',font,offer,512);
        await native('LICE__DestroyFont',font);
        same(await ref('status'),'0','destroying releases the original Windows GDI font');
        return {glyphs:expected[3],digest:expected[4],releasedOnReplace:true,releasedOnDestroy:true};
      } finally {
        await reaper.native.release(font).catch(()=>{});
        await ref('withdraw');
        await reference('probe-audit-font-revoke cleanup');
        await native('LICE__Destroy',bitmap);
      }
    });

  const auditValue=async (kind,variant,capacity,key,request,field,hasStatus)=>{
    const sdk=await reference(`probe-audit-sdk-values ${kind} ${variant} ${capacity} ${key ?? '-'}`);
    if(sdk==='unterminated') blocked('The C++ SDK did not terminate its output within the supplied storage.');
    const result=await request();
    const status=hasStatus ? Number(result.returnValue ?? result) : 1;
    const text=result.out?.[field] ?? '';
    const bytes=bytesFor(text);
    same([status,bytes.length,hashBytes(bytes)],sdk.split(' ').map(Number),
      'C++ SDK status and output for '+kind+'/'+variant+'/'+(key ?? '-'));
    return {status,text,bytes:bytes.length};
  };
  const withTextBuffer=async (capacity,request)=>{
    const buffer=await native('realloc_cmd_register_buf',[],capacity);
    try {
      const result=await request(buffer);
      if(result.status) {
        const tail=bytesFor(result.text).slice(-12);
        same(await native('method',buffer,'ReadBytes',result.bytes-tail.length,tail.length+1),
          [...tail,0],'managed buffer contents and terminator');
      }
      return result;
    } finally { await native('realloc_cmd_clear',buffer); }
  };

  for(const [kind,api,object] of [['midihash','MIDI_GetHash',take],['miditrackhash','MIDI_GetTrackHash',track]])
    await probe('windows-audit-sdk-'+kind,[api],
      'Checks note-only and full hashes after real CC and note edits, plus a short SDK buffer.',async sdk=>{
        const capacity=256;
        const saved=(await native('GetItemStateChunk',item,null,32768,false)).out.strNeedBig;
        let extra;
        const hash=(notesOnly,size=capacity)=>withTextBuffer(size,buffer=>auditValue(kind,+notesOnly,size,null,
          ()=>sdk(api,object,notesOnly,buffer,size),'hashOut',true));
        const both=async()=>[(await hash(false)).text,(await hash(true)).text];
        try {
          check(await native('MIDI_InsertNote',take,false,false,240,360,0,64,100,false),'seed MIDI note');
          const before=await both();
          check(before.every(value=>value.length>4),'live SDK hashes');
          check(await native('MIDI_InsertCC',take,false,false,120,0xb0,0,11,72),'insert MIDI CC');
          const controller=await both();
          check(controller[0]!==before[0] && controller[1]===before[1],'CC changes only the full hash');
          if(kind==='miditrackhash') {
            extra=await native('CreateNewMIDIItemInProj',track,8,9,false);
            const second=await native('GetActiveTake',extra);
            check(await native('MIDI_InsertNote',second,false,false,120,240,0,68,87,false),'seed a second take');
          } else check(await native('MIDI_InsertNote',take,false,false,480,600,0,68,87,false),'insert another note');
          const notes=await both();
          check(notes.every((value,index)=>value!==controller[index]),'note edit changes both hashes');
          for(const notesOnly of [false,true]) {
            const short=await hash(notesOnly,5);
            same(short.text,notes[Number(notesOnly)].slice(0,4),'short hash prefix');
          }
          return {before,controller,notes,short:4,secondTake:Boolean(extra)};
        } finally {
          if(extra) await native('DeleteTrackMediaItem',track,extra);
          await native('SetItemStateChunk',item,saved,false);
        }
      });

  await probe('windows-audit-sdk-midi-scale',['MIDI_GetScale'],
    'Compares scale-off and active scale output, including a short name buffer, against the live C++ SDK.',async sdk=>{
      const toggle=Number(await reference('probe-audit-midi-scale toggle 256'));
      await native('SetMediaItemSelected',item,true);
      await native('Main_OnCommand',40153,0);
      try {
        const editor=await until(()=>native('MIDIEditor_GetActive'),Boolean,'scale editor');
        const active=()=>native('MIDIEditor_GetSetting_int',editor,'scale_enabled');
        const switchScale=async enabled=>{
          if(Number.isInteger(toggle) && toggle>0) await native('MIDIEditor_OnCommand',editor,toggle);
          else {
            const response=await reference('probe-audit-midi-scale click 256');
            if(response!=='clicked') blocked('No MIDI editor action or native key-snap control. '+response);
          }
          await until(active,value=>value===enabled,'key snap state');
        };
        if(await active()===1) await switchScale(0);
        const read=async capacity=>{
          const direct=(await reference('probe-audit-midi-scale read '+capacity)).split(' ').map(Number);
          const value=await withTextBuffer(capacity,async buffer=>{
            const result=await sdk('MIDI_GetScale',take,null,null,buffer,capacity);
            const {rootOut,scaleOut,nameOut}=result.out;
            const bytes=bytesFor(nameOut);
            same([+result.returnValue,rootOut,scaleOut,bytes.length,hashBytes(bytes)],direct,'live scale outputs and C++ status');
            return {status:+result.returnValue,text:nameOut,bytes:bytes.length};
          });
          return {capacity,active:Boolean(value.status),root:direct[1],mask:direct[2],name:value.text};
        };
        const off=await read(256);
        check(!off.active,'scale disabled');
        await switchScale(1);
        const on=await read(256);
        const short=await read(4);
        check(on.active && on.mask>0 && on.root>=0 && on.root<=11 && on.name.length>=short.name.length,
          'active key and scale from the MIDI source');
        return [off,on,short];
      } finally {
        const editor=await native('MIDIEditor_GetActive');
        if(editor) await native('MIDIEditor_OnCommand',editor,2);
      }
    });

  for(const [api,index,value] of [['MIDIEditor_GetMode',0,-1],['MIDIEditor_GetTake',1,null],
    ['MIDIEditor_OnCommand',2,false]])
    await probe('windows-audit-evidence-midi-editor-absent-'+api,[api],
      'Compares the absent MIDI editor result with the native SDK.',async sdk=>{
        const direct=(await reference('probe-audit-midi-editor-absent')).trim().split(/\s+/).map(Number);
        same(direct.length,3,'complete C++ absent-window result');
        same(direct[index],Number(value),'C++ absent-window status');
        const params=api==='MIDIEditor_OnCommand'?[null,0]:[null];
        const returned=await sdk(api,...params).then(result=>({result}),error=>({error:error.code}));
        same(returned,{result:value},'bridge follows the SDK absent-window result');
        const main=await native('GetMainHwnd');
        const wrong=await sdk(api,main,...params.slice(1)).then(()=>null,error=>error.code);
        same(wrong,'INVALID_HANDLE','a different window role still fails validation');
        return {result:value,wrongRole:wrong};
      });

  await probe('windows-audit-sdk-midi-event-list',[
    'MIDIEditor_GetMode','MIDIEditor_GetSetting_int','MIDIEditor_GetSetting_str','MIDIEditor_OnCommand',
  ],'Switches a real editor to event-list view and compares its event count and row text with C++.',async sdk=>{
    const list=Number(await reference('probe-audit-midi-scale list 256'));
    if(!Number.isInteger(list) || list<=0) blocked('No native MIDI event-list view action was found.');
    const saved=(await native('GetItemStateChunk',item,null,32768,false)).out.strNeedBig;
    try {
      check(await native('MIDI_InsertNote',take,false,false,120,240,0,67,100,false),'event list note');
      await native('SetMediaItemSelected',item,true);
      await native('Main_OnCommand',40153,0);
      let editor=await until(()=>native('MIDIEditor_GetActive'),Boolean,'active editor');
      await sdk('MIDIEditor_OnCommand',editor,list);
      editor=await until(async()=>{
        const current=await native('MIDIEditor_GetActive');
        return current && await native('MIDIEditor_GetMode',current)===1?current:null;
      },Boolean,'event list view');
      const expected=(await reference('probe-audit-sdk-values editstate 0 128 list_cnt')).split(' ').map(Number);
      const mode=await sdk('MIDIEditor_GetMode',editor);
      const count=await sdk('MIDIEditor_GetSetting_int',editor,'list_cnt');
      same([mode,count],expected,'native event count and mode');
      check(mode===1 && count>0,'actual event list');
      const rows=[];
      for(const [key,capacity] of [['list_0',512],['list_0',12],['list_10000',128]]) {
        const value=await withTextBuffer(capacity,buffer=>auditValue('edittext',0,capacity,key,
          ()=>sdk('MIDIEditor_GetSetting_str',editor,key,buffer,capacity),'bufOut',true));
        if(capacity===512) check(value.status===1 && /\bmsg=[0-9a-f]+/i.test(value.text),'actual event description');
        rows.push({key,capacity,status:value.status,bytes:value.bytes});
      }
      return {mode,count,rows};
    } finally {
      const editor=await native('MIDIEditor_GetActive');
      if(editor) await native('MIDIEditor_OnCommand',editor,2);
      await native('SetItemStateChunk',item,saved,false);
    }
  });

  for(const [kind,api] of [['polygon','LICE_FillConvexPolygon'],['thick','LICE_ThickFLine']])
    await probe('windows-audit-sdk-'+kind,[api],
      'Compares actual pixels for wide coordinates with native C++ on both memory and system bitmaps.',async sdk=>{
        const rows=[];
        for(const system of [0,1]) {
          const bitmap=await native('LICE_CreateBitmap',system,640,32);
          const expected=(await reference(`probe-audit-geometry ${kind} ${system}`)).split(' ').map(Number);
          try {
            await native('LICE_Clear',bitmap,0xff102030);
            const clipped=kind==='polygon' && system===1;
            if(kind==='polygon') await sdk(api,bitmap,clipped?[-8,18,22,-6]:[604,629,634,609],[4,4,20,22],4,0xffe04060,.75,0);
            else await sdk(api,bitmap,604.25,5.5,634.75,22.25,0xffe04060,.75,0,system?5:1);
            const pixels=await native('method',bitmap,'ReadPixels',clipped?0:600,0,40,32);
            const changed=pixels.filter(pixel=>pixel!==0xff102030).length;
            same([changed,bitmapDigest(pixels)],expected,'C++ pixel count and digest');
            check(changed>0,'visible pixels');
            if(kind==='polygon' && system===0)
              same(await sdk(api,bitmap,[1,2,3],[1,2,3,4],4,0xffffffff,1,0).then(()=>null,error=>error.code),
                'INVALID_ARGUMENT','coordinate arrays must match the declared vertex count');
            rows.push({system,clipped,changed,digest:expected[1],width:kind==='thick'?(system?5:1):null});
          } finally { await native('LICE__Destroy',bitmap); }
        }
        return rows;
      });

  await probe('windows-audit-sdk-track-template',['Main_SaveProjectEx'],
    'Compares all native selected-track template options and the actual resulting media and envelope chunks.',async sdk=>{
      await native('SetOnlyTrackSelected',track);
      const envelope=await native('GetFXEnvelope',track,0,0,true);
      check(envelope?.handle && await native('InsertEnvelopePoint',envelope,.25,.5,0,0,false,false),'actual track envelope point');
      const rows=[];
      const structure=text=>['TRACK','ITEM','PARMENV'].map(tag=>
        (text.match(new RegExp('^\\s*<'+tag+'(?:[ \\r\\n]|$)','gm')) ?? []).length);
      for(const flags of [1,3,5,7]) {
        const direct=await reference('probe-audit-track-template '+flags);
        const output='sdk120-bridge-'+flags+'.RTrackTemplate';
        const expected=structure(await reaper.fs.readText(direct));
        await sdk('Main_SaveProjectEx',0,directory+'/'+output,flags);
        const actual=structure(await reaper.fs.readText(output));
        same(actual,expected,'serialized structure matches C++ under flags '+flags);
        check(actual[0]===1 && Boolean(actual[1])===Boolean(flags&2) && Boolean(actual[2])===Boolean(flags&4),
          'selected track and option-specific media/envelope payloads');
        rows.push({flags,tracks:actual[0],items:actual[1],envelopes:actual[2]});
      }
      return rows;
    });

  await probe('windows-audit-sdk-png-resource',['LICE_LoadPNGFromResource'],
    'Checks host executable PNG pixels and destination reuse against an actual native module resource.',async sdk=>{
      const missing=await sdk('LICE_LoadPNGFromResource',null,'SDK120_RESOURCE_NOT_PRESENT',null);
      same(missing,null,'missing host PNG resource');
      const direct=await reference('probe-audit-png-resource read');
      if(direct==='none') blocked('The REAPER executable exposes no decodable PNG resource under the SDK PNG type.');
      const [name,result]=direct.split('\t');
      const resource=name.startsWith('#')?Number(name.slice(1)):name;
      const [width,height,digest]=result.split(' ').map(Number);
      const destination=await native('LICE_CreateBitmap',0,1,1);
      let allocated=null;
      try {
        allocated=await sdk('LICE_LoadPNGFromResource',null,resource,null);
        check(allocated?.handle,'SDK loaded host image resource');
        same(await sdk('LICE_LoadPNGFromResource',null,resource,destination),destination,'reuse managed bitmap');
        for(const bitmap of [allocated,destination]) {
          same([await native('LICE__GetWidth',bitmap),await native('LICE__GetHeight',bitmap)],[width,height],'resource dimensions');
          const pixels=await native('method',bitmap,'ReadPixels',0,0,Math.min(width,16),Math.min(height,16));
          same(bitmapDigest(pixels),digest,'SDK resource pixels');
        }
        return {resource,width,height,digest,reused:true};
      } finally {
        if(allocated) await native('LICE__Destroy',allocated);
        await native('LICE__Destroy',destination);
      }
    });

  await probe('windows-audit-published-png-module',['LICE_LoadPNGFromResource'],
    'Loads a published DLL resource and compares its exact pixels with the C++ SDK.',async sdk=>{
      const module={nativeModule:'sdk-audit-png-module'};
      const [name,data]=(await reference('probe-audit-png-resource external')).split('\t');
      check(name==='#734' && data,'native DLL PNG resource loaded');
      const expected=data.split(' ').map(Number);
      const dest=await native('LICE_CreateBitmap',0,1,1);
      let owned;
      try {
        owned=await sdk('LICE_LoadPNGFromResource',module,734,null);
        check(owned?.handle,'new module bitmap');
        same(await sdk('LICE_LoadPNGFromResource',module,734,dest),dest,'module PNG reused destination');
        same(await sdk('LICE_LoadPNGFromResource',module,735,null),null,'missing module resource');
        same(await reference('probe-audit-png-resource revoke'),'revoked','module owner revoked access');
        same(await sdk('LICE_LoadPNGFromResource',module,734,null).then(()=>null,e=>e.code),'INVALID_HANDLE','revoked module');
        for (const bitmap of [owned,dest]) {
          const size=[await native('LICE__GetWidth',bitmap),await native('LICE__GetHeight',bitmap)];
          const pixels=await native('method',bitmap,'ReadPixels',0,0,...size);
          same([...size,bitmapDigest(pixels)],expected,'pixels independent of the module publication');
        }
        return {resource:734,digest:expected[2],destinationReused:true,revoked:true};
      } finally {
        await reference('probe-audit-png-resource revoke');
        if (owned) await native('LICE__Destroy',owned);
        await native('LICE__Destroy',dest);
      }
    });

  await probe('windows-audit-published-png-mapping',['LICE_LoadPNGFromResource'],
    'Compares DLL data and image resource mappings to the SDK and keeps decoded pixels after unmapping.',async sdk=>{
      const module={nativeModule:'sdk-audit-png-module'};
      const observations=[];
      for (const kind of ['data','image']) {
        let bitmap;
        try {
          const [name,result]=(await reference('probe-audit-png-resource '+kind)).split('\t');
          check(name==='#734' && result,'C++ loaded the '+kind+' mapping');
          const expected=result.split(' ').map(Number);
          bitmap=await sdk('LICE_LoadPNGFromResource',module,734,null);
          check(bitmap?.handle,'bridge loaded the '+kind+' mapping');
          same(await reference('probe-audit-png-resource unmap'),'revoked','resource mapping released');
          const pixels=await native('method',bitmap,'ReadPixels',0,0,2,2);
          same(bitmapDigest(pixels),expected[2],'decoded pixels survive unmapping');
          observations.push({kind,digest:expected[2]});
        } finally {
          if (bitmap) await native('LICE__Destroy',bitmap);
          await reference('probe-audit-png-resource unmap');
        }
      }
      return observations;
    });

  await probe('windows-audit-sdk-menuhash',['Menu_GetHash'],
    'Compares built-in menu hashes, missing menus and short storage for the three documented flags.',async sdk=>{
      const names=['Main file','Main edit','Track control panel context','Media item context','Main toolbar','ReaWeb SDK nonexistent menu'];
      let index=-1;
      for(let i=0;i<names.length-1;++i) {
        const [found,length]=(await reference(`probe-audit-sdk-values menuhash 0 128 ${i}`)).split(' ').map(Number);
        if(found && length>0) { index=i; break; }
      }
      if(index<0) blocked('No tested built-in menu name returned a positive default hash in the C++ SDK.');
      const rows=[];
      for(const [menu,flag,capacity] of [[index,0,128],[index,1,128],[index,2,128],[index,0,5],[5,0,128]]) {
        const value=await withTextBuffer(capacity,buffer=>auditValue('menuhash',flag,capacity,String(menu),
          ()=>sdk('Menu_GetHash',names[menu],flag,buffer,capacity),'hashOut',true));
        rows.push({menu:names[menu],flag,capacity,status:value.status,bytes:value.bytes});
      }
      check(rows[0].status===1 && rows[0].bytes>4 && rows[3].bytes<rows[0].bytes,'real default menu and short output');
      return rows;
    });

  await probe('windows-audit-sdk-point',['GetThingFromPoint'],
    'Compares TCP hits, non-track arrange context and short buffers against C++ screen coordinates.',async sdk=>{
      const positions=(await reference('probe-audit-point locate 0 0 256')).split(';');
      const showFX=positions[0]==='none';
      const points=[];
      if(!showFX) points.push(['panel',positions[0].split(' ').map(Number),true]);
      if(positions[1]!=='none') points.push(['arrange',positions[1].split(' ').map(Number),false]);
      points.push(['outside',[-30000,-30000],false]);
      const rows=[];
      if(showFX) await native('TrackFX_Show',track,0,3);
      try {
        if(showFX) {
          const fx=await until(()=>reference('probe-audit-point fx 0 0 256'),value=>value!=='none','floating FX');
          points.unshift(['fx',fx.split(' ').map(Number),true]);
        }
        for(const [kind,[x,y],present] of points) {
          for(const capacity of kind==='outside'?[256]:kind==='fx'?[5]:[256,5]) {
            const expected=(await reference(`probe-audit-point read ${x} ${y} ${capacity}`)).split(' ').map(Number);
            const hit=await withTextBuffer(capacity,async buffer=>{
              const result=await sdk('GetThingFromPoint',x,y,buffer,capacity);
              same(result.returnValue,present?track:null,'SDK hit object '+kind);
              const text=result.out.infoOut;
              const bytes=bytesFor(text);
              same([+present,bytes.length,hashBytes(bytes)],expected,'C++ context bytes');
              return {status:1,text,bytes:bytes.length};
            });
            if(kind==='panel' && capacity===256) check(hit.text.startsWith('tcp'),'actual TCP context');
            if(kind==='fx') check(hit.text.startsWith('fx_'),'actual short FX context');
            if(kind==='arrange' && capacity===256) check(hit.text.startsWith('arrange'),'valid context without a track');
            rows.push({kind,capacity,present,context:hit.text});
          }
        }
        return rows;
      } finally { if(showFX) await native('TrackFX_Show',track,0,2); }
    });

  await probe('windows-audit-sdk-trackchunk',['GetTrackStateChunk'],
    'Compares current serialized track state and bounded output with the SDK for both undo flags.',async sdk=>{
      const name='SDK160 Changed Track';
      const old=(await native('GetSetMediaTrackInfo_String',track,'P_NAME',null,false)).out.stringNeedBig;
      const rows=[];
      try {
        check(await native('GetSetMediaTrackInfo_String',track,'P_NAME',name,true),'change actual track state');
        for(const [undo,capacity] of [[false,32768],[true,32768],[false,8]]) {
          const value=await withTextBuffer(capacity,buffer=>auditValue('trackchunk',+undo,capacity,null,
            ()=>sdk('GetTrackStateChunk',track,buffer,capacity,undo),'strNeedBig',true));
          check(capacity===8 ? value.bytes===7 : value.status===1 && value.text.includes(name),'chunk reflects actual track');
          rows.push({undo,capacity,bytes:value.bytes});
        }
        return rows;
      } finally { await native('GetSetMediaTrackInfo_String',track,'P_NAME',old,true); }
    });

  await probe('windows-audit-sdk-image',['image_resolve_fn'],
    'Compares full-access image paths and short buffer results directly with the C++ SDK.',async sdk=>{
      const rows=[];
      for(const [file,capacity] of [['probe.png',4096],['missing.png',4096],['probe.png',8]]) {
        const path=directory.replace(/\\/g,'/')+'/sdk-332/'+file;
        const value=await withTextBuffer(capacity,buffer=>auditValue('imagepath',0,capacity,file,
          ()=>sdk('image_resolve_fn',path,buffer,capacity),'out',false));
        if(file==='probe.png') check(capacity===8 ? value.bytes===7 : /probe\.png$/i.test(value.text),'actual resolved path');
        rows.push({file,capacity,bytes:value.bytes});
      }
      return rows;
    });

  await probe('windows-audit-sdk-image-scoped',['image_resolve_fn'],
    'Checks a short output for a valid entry-local image and confirms outside paths remain denied.',async sdk=>{
      const api='image_resolve_fn';
      const path='sdk-332/probe.png';
      const full=(await sdk(api,path,null,4096)).out.out;
      same(full.replace(/\\/g,'/'),directory.replace(/\\/g,'/')+'/'+path,'validated local image path');
      const short=await withTextBuffer(8,async buffer=>{
        const {out}=await sdk(api,path,buffer,8);
        same(out.out,full.slice(0,7),'bounded prefix of validated path');
        return {status:1,text:out.out,bytes:bytesFor(out.out).length};
      });
      const rejected=await native('realloc_cmd_register_buf',[25,42],8);
      try {
        const outside=await sdk(api,'../outside.png',rejected,8).then(()=>false,()=>true);
        check(outside,'outside entry path rejected');
        same(await native('method',rejected,'ReadBytes',0,2),[25,42],'rejected path does not write to the buffer');
        return {full:bytesFor(full).length,short:short.bytes,outside};
      } finally { await native('realloc_cmd_clear',rejected); }
    });

  await probe('windows-audit-sdk-keyformat',['kbd_formatKeyName'],
    'Compares actual formatted virtual and modified keys with the native SDK.',async sdk=>{
      const rows=[];
      for(const [index,[fVirt,key]] of [[1,32],[9,75],[17,112],[5,49]].entries()) {
        const value=await auditValue('keyformat',index,4096,null,
          ()=>sdk('kbd_formatKeyName',{fVirt,key},null),'s',false);
        check(value.bytes>0,'SDK key label');
        rows.push({fVirt,key,label:value.text});
      }
      check(new Set(rows.map(r=>r.label)).size===4,'distinct accelerator labels');
      return rows;
    });

  await probe('windows-audit-evidence-keyformat-flags',['kbd_formatKeyName'],
    'Compares character and virtual accelerator flags, including combined modifiers and no-invert.',async sdk=>{
      const rows=[];
      for(const [offset,[fVirt,key]] of [[0,32],[3,75],[13,112],[29,49]].entries()) {
        const value=await auditValue('keyformat',offset+4,4096,null,
          ()=>sdk('kbd_formatKeyName',{fVirt,key},null),'s',false);
        rows.push({fVirt,key,label:value.text});
      }
      check(rows.some(({label})=>label.includes('Ctrl')&&label.includes('Shift')),'combined modifiers are formatted');
      return rows;
    });

  await probe('windows-audit-sdk-commandname',['kbd_getCommandName'],
    'Compares a bound action in both Main and MIDI Editor plus a missing command.',async sdk=>{
      const results=[];
      for(const [mode,id] of [[0,0],[1,32060]]) {
        const section=await native('SectionFromUniqueID',id);
        check(section?.handle,'actual action section '+id);
        let assigned=40044;
        if(await native('CountActionShortcuts',section,assigned)<1) {
          assigned=0;
          for(let i=0;i<128;++i) {
            const candidate=(await native('kbd_enumerateActions',section,i,null)).returnValue;
            if(candidate>0 && await native('CountActionShortcuts',section,candidate)>0) { assigned=candidate; break; }
          }
        }
        check(assigned,'bound action in section '+id);
        for(const command of [assigned,2147483647]) {
          const value=await auditValue('commandname',mode,4096,String(command),
            ()=>sdk('kbd_getCommandName',command,null,section),'s',false);
          check(command===assigned ? value.bytes>0 : value.bytes===0,'assigned or missing shortcut');
          results.push({section:id,command,label:value.text});
        }
      }
      return results;
    });

  await probe('windows-audit-sdk-projectinfo',['GetSetProjectInfo_String'],
    'Compares project settings, indexed track groups and seeded render metadata with C++.',async sdk=>{
      const api='GetSetProjectInfo_String';
      const values=[];
      for(const [key,text] of [['PROJECT_TITLE','SDK 工程'],['PROJECT_AUTHOR','SDK 署名'],
        ['TRACK_GROUP_NAME:7','SDK Group 7'],['RENDER_PATTERN','sdk175-$project']]) {
        const saved=(await native(api,0,key,null,false)).out.valuestrNeedBig ?? '';
        try {
          check(await sdk(api,0,key,text,true),'write '+key);
          const value=await auditValue('projectinfo',0,65536,key,()=>sdk(api,0,key,null,false),'valuestrNeedBig',true);
          check(value.status===1 && value.text===text,'read actual project value');
          values.push({key,bytes:value.bytes});
        } finally { await native(api,0,key,saved,true); }
      }
      const identifier='ID3:TALB';
      const original=(await native(api,0,'RENDER_METADATA',identifier,false)).out.valuestrNeedBig ?? '';
      try {
        check(await sdk(api,0,'RENDER_METADATA',identifier+'|SDK175 album',true),'write render album metadata');
        const value=await auditValue('projectinfo',0,65536,'METADATA_ALBUM',
          ()=>sdk(api,0,'RENDER_METADATA',identifier,false),'valuestrNeedBig',true);
        same(value.text,'SDK175 album','initial input selects the metadata key');
        const list=(await sdk(api,0,'RENDER_METADATA','',false)).out.valuestrNeedBig;
        check(list.split(';').includes(identifier),'defined render metadata key is enumerated');
        values.push({key:'RENDER_METADATA',bytes:value.bytes});
      } finally { await native(api,0,'RENDER_METADATA',identifier+'|'+original,true); }
      return values;
    });

  await probe('windows-audit-sdk-projectnotes',['GetSetProjectNotes'],
    'Checks the SDK-ignored capacity during a notes write, plus complete and truncated UTF-8 output.',async sdk=>{
      const api='GetSetProjectNotes';
      const original=(await native(api,0,false,null,4096)).out.notesNeedBig;
      const notes='SDK Notes\n第二行 🎵\nEnd';
      const [status,length,hash]=(await reference('probe-audit-sdk-values projectnotes 1 512 -')).split(' ').map(Number);
      const control=bytesFor('SDK175 native control');
      same([status,length,hash],[1,control.length,hashBytes(control)],'direct SDK writes with zero capacity');
      try {
        await sdk(api,0,true,notes,0);
        const result=[];
        for(const capacity of [512,5]) {
          const value=await withTextBuffer(capacity,buffer=>auditValue('projectnotes',0,capacity,null,
            ()=>sdk(api,0,false,buffer,capacity),'notesNeedBig',false));
          same(value.text,capacity===512?notes:'SDK ','live project notes');
          result.push({capacity,bytes:value.bytes,ignoredWriteCapacity:0});
        }
        const second='managed SDK notes';
        const buffer=await native('realloc_cmd_register_buf',[...bytesFor(second),0],64);
        try {
          await sdk(api,0,true,buffer,0);
          const value=await auditValue('projectnotes',0,128,null,()=>sdk(api,0,false,null,128),'notesNeedBig',false);
          same(value.text,second,'managed input also ignores write capacity');
          result.push({managed:true,bytes:value.bytes,ignoredWriteCapacity:0});
        } finally { await native('realloc_cmd_clear',buffer); }
        return result;
      } finally { await native(api,0,true,original,4096); }
    });

  for(const [kind,api] of [['markerprop','GetSetRegionOrMarkerInfo'],['markertext','GetSetRegionOrMarkerInfo_String']])
    await probe('windows-audit-sdk-'+kind,[api],
      'Compares actual regions and markers, including typed updates, names and GUIDs.',async sdk=>{
        const results=[];
        for(const region of [false,true]) {
          const marker=await native('AddRegionOrMarker',0,region,.5,1.5,'SDK marker',31,0);
          check(marker?.handle,'create fixture region or marker');
          try {
            if(kind==='markertext') {
              for(const text of ['标记 🎵','']) {
                check(await sdk(api,0,marker,'P_NAME',text,true),'update or clear marker name');
                const name=await auditValue('markertext',0,4096,'P_NAME',
                  ()=>sdk(api,0,marker,'P_NAME',null,false),'stringNeedBig',true);
                same(name.text,text,'name after native write');
              }
              const guid=await auditValue('markertext',0,4096,'GUID',
                ()=>sdk(api,0,marker,'GUID',null,false),'stringNeedBig',true);
              check(/^\{[\dA-F-]+\}$/i.test(guid.text),'live SDK marker GUID');
              results.push({region,cleared:true,guid:true});
            } else {
              const read=(key,expected)=>auditValue('markerprop',0,128,key,async()=>{
                const value=await sdk(api,0,marker,key,null);
                same(Number(value),Number(expected),'typed marker '+key);
                return {out:{value:String(Number(value))}};
              },'value',false);
              const properties=[['D_STARTPOS',.625],['I_CUSTOMCOLOR',0x1234567],['B_HIDDEN',true]];
              if(region) properties.push(['D_ENDPOS',1.875]);
              for(const [key,value] of properties) {
                await sdk(api,0,marker,key,value);
                await read(key,value);
              }
              await read('B_ISREGION',region);
              results.push({region,typed:properties.map(p=>p[0])});
            }
          } finally { await native('DeleteProjectMarker',0,31,region); }
        }
        return results;
      });

  await probe('windows-audit-sdk-midisupport',['GetSetTrackMIDISupportFile'],
    'Checks the MIDI colormap, bank selection, default setter and clear against the C++ SDK.',async sdk=>{
      const api='GetSetTrackMIDISupportFile';
      const results=[];
      const query=(selector)=>auditValue('midisupport',selector,4096,null,async()=>{
        const value=await sdk(api,0,track,selector,null);
        return {returnValue:Number(value!==null),out:{path:value ?? ''}};
      },'path',true);
      const originals=[];
      for(const selector of [0,1]) originals.push((await query(selector)).text);
      try {
        for(const [selector,filename] of [[0,'sdk175-colormap.png'],[1,'sdk175-track.reabank'],[2,'sdk175-default.reabank']]) {
          await sdk(api,0,track,selector,directory+'/'+filename);
          const value=await query(selector===2?1:selector);
          check(value.status===1 && value.text.toLowerCase().endsWith(filename),'SDK matrix selected actual MIDI support file');
          results.push({selector,filename});
        }
        await sdk(api,0,track,1,'');
        const cleared=await query(1);
        check(cleared.text.endsWith('sdk175-default.reabank'),'empty filename returns the configured default');
        return {results,cleared:true};
      } finally {
        for(const selector of [0,1]) await native(api,0,track,selector,originals[selector]);
      }
    });

  for(const [kind,api] of [['sendprop','GetSetTrackSendInfo'],['sendtext','GetSetTrackSendInfo_String']])
    await probe('windows-audit-sdk-'+kind,[api],
      'Compares sends, receives, UI order and hardware outputs with native SDK readback.',async sdk=>{
        const hardware=await native('CreateTrackSend',track,null);
        check(hardware===0,'create hardware routing entry without playback');
        const results=[];
        try {
          for(const [index,category,owner] of [[0,0,track],[1,-1,target],[2,0x10000000,track],[3,1,track]]) {
            if(kind==='sendtext') {
              const key='P_EXT:SDK175';
              const text='route 🎵 '+index;
              check(await sdk(api,owner,category,0,key,text,true),'set route text');
              const read=await auditValue(kind,index,4096,key,()=>sdk(api,owner,category,0,key,null,false),'stringNeedBig',true);
              check(read.status===1 && read.text===text,'actual route extension state');
              results.push({category,bytes:read.bytes});
              continue;
            }
            const changed=[];
            for(const [key,value] of [['B_PHASE',true],['D_VOL',.625],['I_DSTCHAN',1024]]) {
              const original=await native(api,owner,category,0,key,null);
              try {
                await sdk(api,owner,category,0,key,value);
                await auditValue(kind,index,128,key,async()=>{
                  const actual=await sdk(api,owner,category,0,key,null);
                  same(actual,value,'actual route property '+key);
                  return {out:{value:String(typeof actual==='boolean'?Number(actual):actual)}};
                },'value',false);
                changed.push(key);
              } finally { await native(api,owner,category,0,key,original); }
            }
            const slotKey='I_SLOT_HINT';
            const slots=[0,1];
            const originalHints=[];
            for(const physical of slots) originalHints.push(await native(api,track,physical,0,slotKey,null));
            const restoreHints=async()=>{
              for(const physical of slots) await native(api,track,physical,0,slotKey,originalHints[physical]);
            };
            const directRead=async()=>{
              const data=[];
              for(const selector of [index,0,3])
                data.push(await reference(`probe-audit-sdk-values ${kind} ${selector} 128 ${slotKey}`));
              return data;
            };
            let hint;
            try {
              const before=await directRead();
              same(await reference(`probe-audit-sdk-values ${kind} ${index} 128 SLOT_WRITE`),
                'written','C++ route hint setter');
              const expected=await directRead();
              await restoreHints();
              same(await directRead(),before,'restore stable routing slots before bridge write');
              await sdk(api,owner,category,0,slotKey,2);
              hint=await sdk(api,owner,category,0,slotKey,null);
              same(await directRead(),expected,'actual C++ hint write parity for category '+category);
              const text=bytesFor(String(hint ?? ''));
              same([Number(hint!==null),text.length,hashBytes(text)],expected[0].split(' ').map(Number),
                'bridge hint read for category '+category);
            } finally { await restoreHints(); }
            const key=category<0?'P_SRCTRACK':'P_DESTTRACK';
            const identity=await auditValue(kind,index,128,key,async()=>{
              const present=await sdk(api,owner,category,0,key,null);
              if(category===1) same(present,null,'hardware output has no destination track');
              else if(category===0 || category<0 || present)
                same(present,category<0?track:target,'SDK route owner identity');
              return {returnValue:Number(Boolean(present)),out:{value:present?'1':''}};
            },'value',true);
            results.push({category,changed,slotHint:hint,trackIdentity:Boolean(identity.status)});
          }
          return results;
        } finally { await native('RemoveTrackSend',track,1,hardware); }
      });

  for(const [kind,api] of [['trackstate','GetSetTrackState'],['trackstate2','GetSetTrackState2']])
    await probe('windows-audit-sdk-'+kind,[api],
      'Compares actual track chunk reads, name replacement and short output in each SDK undo mode.',async sdk=>{
        const capacity=32768;
        const saved=(await native('GetTrackStateChunk',track,null,capacity,false)).out.strNeedBig;
        const extended=kind==='trackstate2';
        const result=[];
        for(const undo of extended?[false,true]:[false]) {
          const extra=extended?[undo]:[];
          const read=size=>withTextBuffer(size,buffer=>auditValue(kind,+undo,size,null,
            ()=>sdk(api,track,buffer,size,...extra),'str',true));
          const original=await read(capacity);
          check(original.status===1 && original.text.startsWith('<TRACK'),'real track chunk');
          const name='SDK175 Track State';
          const text=original.text.replace(/^NAME .+$/m,'NAME "'+name+'"');
          check(text!==original.text,'fixture has a track name');
          try {
            check((await sdk(api,track,text,capacity,...extra)).returnValue,'replace track state');
            const value=await read(capacity);
            check(value.text.includes(name),'C++ reads changed chunk');
            const short=await read(8);
            same((await native('GetTrackName',track,null,256)).out.bufOut,name,'track name changed');
            result.push({undo,bytes:value.bytes,short:short.bytes});
          } finally { await native('SetTrackStateChunk',track,saved,false); }
        }
        return result;
      });

  await probe('windows-audit-sdk-takemarker',['GetTakeMarker'],
    'Checks full and truncated UTF-8 marker names, raw buffer bytes and optional color.',async sdk=>{
      const color=0x01332211;
      const name='检查🎵';
      const index=await native('SetTakeMarker',take,-1,name,.625,color);
      same(index,0,'take marker fixture');
      const rows=[];
      try {
        for(const capacity of [128,8]) {
          const raw=(await reference('probe-audit-sdk-values takemarker 0 '+capacity+' -')).split(' ').map(Number);
          const buffer=await native('realloc_cmd_register_buf',[],capacity);
          try {
            const result=await sdk('GetTakeMarker',take,index,buffer,capacity,capacity===8?{omit:true}:null);
            const bytes=await native('method',buffer,'ReadBytes',0,raw[2]+1);
            same([result.returnValue,hashBytes(bytes)],[raw[0],raw[3]],'SDK position and exact output bytes');
            same(result.out.colorOutOptional,capacity===8?null:raw[1],'optional color');
            same(result.out.nameOut,capacity===8?'检查':name,'complete visible UTF-8');
            rows.push({capacity,rawBytes:raw[2],visibleBytes:bytesFor(result.out.nameOut).length,color:result.out.colorOutOptional});
          } finally { await native('realloc_cmd_clear',buffer); }
        }
        return rows;
      } finally { await native('DeleteTakeMarker',take,index); }
    });

  const moveItemChunk=chunk=>{
    const edited=chunk.replace(/^POSITION [^\r\n]+/m,'POSITION 0.625');
    check(edited!==chunk && /^POSITION 0\.625$/m.test(edited),'fixture has a writable position');
    return edited;
  };

  for(const [kind,api] of [['envelope','SetEnvelopeStateChunk'],['item','SetItemStateChunk'],['track','SetTrackStateChunk']])
    await probe('windows-audit-evidence-'+kind+'-undo-chunk',[api],
      'Applies a real SDK state block with isundo enabled and observes the changed host state.',async sdk=>{
        const chunkApi=api.replace('Set','Get');
        const owner=kind==='envelope'?await native('GetFXEnvelope',track,0,0,true):kind==='item'?item:target;
        const saved=(await native(chunkApi,owner,null,32768,false)).out.strNeedBig;
        let chunk=saved;
        if(kind==='envelope') {
          check(await native('InsertEnvelopePoint',owner,9,.375,0,0,false,false),'control envelope point');
          chunk=(await native(chunkApi,owner,null,32768,false)).out.strNeedBig;
        }
        try {
          const title='SDK audit undo chunk';
          const proposed=kind==='item'?moveItemChunk(chunk):kind==='track'
            ?chunk.replace(/(^|\n)(\s*NAME)[^\r\n]*/,'$1$2 "'+title+'"')
            :chunk.replace(/(^|\n)(\s*PT 9(?:\.0+)? )[^ \r\n]*/,(_,newline,prefix)=>newline+prefix+'0.625');
          check(proposed!==chunk,'updated allocated state block');
          check(await sdk(api,owner,proposed,true),'SDK accepted the isundo state block');
          if(kind==='item') same(await native('GetMediaItemInfo_Value',owner,'D_POSITION'),.625,'item moved');
          else if(kind==='track') same((await native('GetTrackName',owner,null,256)).out.bufOut,title,'track renamed');
          else {
            const pos=await native('GetEnvelopePointByTime',owner,9);
            same((await native('GetEnvelopePoint',owner,pos,null,null,null,null,null)).out.valueOut,.625,'envelope value changed');
          }
          return {undo:true,kind,effect:true};
        } finally {await native(api,owner,saved,false);}
      });
  for(const [kind,api] of [['itemstate','GetSetItemState'],['itemstate2','GetSetItemState2']])
    await probe('windows-audit-sdk-'+kind,[api],
      'Checks legacy item chunks, short output and a real position change against the C++ SDK.',async sdk=>{
        const capacity=32768;
        const saved=(await native('GetItemStateChunk',item,null,capacity,false)).out.strNeedBig;
        const extended=kind==='itemstate2';
        const observations=[];
        for(const undo of extended?[false,true]:[false]) {
          const flags=extended?[undo]:[];
          const read=size=>withTextBuffer(size,buffer=>auditValue(kind,+undo,size,null,
            ()=>sdk(api,item,buffer,size,...flags),'str',true));
          const before=await read(capacity);
          check(before.status===1 && before.text.startsWith('<ITEM'),'full native item chunk');
          try {
            const write=await sdk(api,item,moveItemChunk(before.text),capacity,...flags);
            same(write.returnValue,true,'legacy item chunk write');
            const after=await read(capacity);
            same(await native('GetMediaItemInfo_Value',item,'D_POSITION'),0.625,'actual item position');
            check(/^POSITION 0\.625$/m.test(after.text),'C++ observes the changed item chunk');
            const short=await read(8);
            check(short.bytes<after.bytes,'bounded output');
            observations.push({undo,bytes:after.bytes,short:short.bytes,position:0.625});
          } finally { await native('SetItemStateChunk',item,saved,false); }
        }
        return observations;
      });

  for(const [kind,api,object,fields,pointer,identifier] of [
    ['itemprop','GetSetMediaItemInfo',item,[['B_MUTE_ACTUAL',true],['C_LOCK',1],['I_GROUPID',17],['D_VOL',0.625],
      ['F_FREEMODE_Y',0.25]],['P_TRACK',track],'IP_ITEMNUMBER'],
    ['trackprop','GetSetMediaTrackInfo',track,[['B_PHASE',true],['C_BEATATTACHMODE',2],['I_CUSTOMCOLOR',0x1000012],
      ['D_VOL',0.625],['F_MCP_FXSEND_SCALE',0.25]],['P_PROJECT',null],'IP_TRACKNUMBER'],
  ]) await probe('windows-audit-sdk-'+kind,[api],
    'Checks the C++ property storage types and return semantics plus actual writes and borrowed identities.',async sdk=>{
      const scalar=(key,accept=null)=>auditValue(kind,0,128,key,async()=>{
        const value=await sdk(api,object,key,null);
        if(accept) accept(value);
        return {returnValue:1,out:{value:String(typeof value==='boolean'?Number(value):value)}};
      },'value',true);
      const output=[];
      for(const [key,value] of fields) {
        const saved=await native(api,object,key,null);
        try {
          await sdk(api,object,key,value);
          await scalar(key,actual=>same(actual,value,'live '+key));
          output.push({key,value});
        } finally { await native(api,object,key,saved); }
      }
      const pointerObject=pointer[1] ?? (await native('EnumProjects',-1,null,0)).returnValue;
      await auditValue(kind,0,128,pointer[0],async()=>{
        same(await sdk(api,object,pointer[0],null),pointerObject,'borrowed SDK object identity');
        return {returnValue:1,out:{value:'1'}};
      },'value',true);
      await scalar(identifier,value=>same(value,kind==='itemprop'?0:1,'direct integer return'));
      if(kind==='trackprop') {
        const original=await native(api,track,'I_FREEMODE',null);
        try {
          await native(api,track,'I_FREEMODE',2);
          await native(api,track,'I_NUMFIXEDLANES',2);
          await native('UpdateTimeline');
          const key='C_LANEPLAYS:0';
          await sdk(api,track,'C_LANEPLAYS:1',1);
          await scalar(key,actual=>same(actual,0,'second lane plays before switching'));
          await sdk(api,track,key,1);
          await scalar(key,actual=>same(actual,1,'first fixed lane plays exclusively'));
          same(await sdk(api,track,'C_LANEPLAYS:-1',null).then(()=>null,error=>error.code),
            'INVALID_ARGUMENT','negative lane index rejected');
          output.push({key,value:1});
        } finally { await native(api,track,'I_FREEMODE',original); }
        const height=await native(api,track,'I_HEIGHTOVERRIDE',null);
        await native(api,track,'I_HEIGHTOVERRIDE',96);
        const locked=await sdk(api,track,'B_HEIGHTLOCK',null);
        try {
          await sdk(api,track,'B_HEIGHTLOCK',!locked);
          await scalar('B_HEIGHTLOCK',actual=>same(actual,!locked,'native track height lock'));
          output.push({key:'B_HEIGHTLOCK',value:!locked});
        } finally {
          await native(api,track,'B_HEIGHTLOCK',locked);
          await native(api,track,'I_HEIGHTOVERRIDE',height);
        }
      }
      return {properties:output,identity:pointer[0],identifier};
    });

  for(const [kind,api,object,fields] of [
    ['itemtext','GetSetMediaItemInfo_String',item,[['P_NOTES','审核🎵\n第二行'],['P_EXT:SDK185','item-extension']]],
    ['taketext','GetSetMediaItemTakeInfo_String',take,[['P_NAME','音频 take 🎵'],['P_EXT:SDK185','take-extension'],
      ['P_EXT:ORIGINAL_FILENAME','source.wav']]],
    ['tracktext','GetSetMediaTrackInfo_String',track,[['P_NAME','轨道 A 🎵'],['P_EXT:SDK185','track-extension'],
      ['P_RAZOREDITS','0.5 1.5 ""']]],
  ]) await probe('windows-audit-sdk-'+kind,[api],
    'Writes documented text fields and compares Unicode, GUID and persisted properties with the C++ SDK.',async sdk=>{
      const read=key=>auditValue(kind,0,4096,key,()=>sdk(api,object,key,null,false),'stringNeedBig',true);
      const written=[];
      for(const [key,value] of fields) {
        const saved=(await native(api,object,key,null,false)).out.stringNeedBig ?? '';
        try {
          check(await sdk(api,object,key,value,true),'write '+key);
          const result=await read(key);
          if(key==='P_RAZOREDITS') same(result.text.trim().split(/\s+/).map((x,i)=>i<2?Number(x):x),[0.5,1.5,'""'],'razor edit range');
          else same(result.text,value,'SDK text readback '+key);
          written.push({key,bytes:result.bytes});
        } finally { await native(api,object,key,saved,true); }
      }
      const guid=await read('GUID');
      check(guid.status===1 && /^\{[\dA-F-]+\}$/i.test(guid.text),'actual GUID text');
      if(kind==='tracktext') {
        const original=await native('GetSetMediaTrackInfo',track,'I_FREEMODE',null);
        try {
          await native('GetSetMediaTrackInfo',track,'I_FREEMODE',2);
          await native('GetSetMediaTrackInfo',track,'I_NUMFIXEDLANES',2);
          const key='P_LANENAME:0';
          check(await sdk(api,track,key,'SDK lane',true),'fixed lane name write');
          const result=await read(key);
          same(result.text,'SDK lane','real fixed lane name');
          written.push({key,bytes:result.bytes});
        } finally { await native('GetSetMediaTrackInfo',track,'I_FREEMODE',original); }
      }
      return {written,guid:true};
    });

  await probe('windows-audit-evidence-tracktext-layouts',['GetSetMediaTrackInfo_String'],
    'Checks the remaining track string properties against the native getter and restores the fixture track.',async sdk=>{
      const api='GetSetMediaTrackInfo_String';
      const live=()=>native('GetTrack',0,0);
      const read=(key,variant,owner)=>auditValue('tracktext',variant,4096,key,
        ()=>sdk(api,owner,key,null,false),'stringNeedBig',true);
      const originalTrack=(await native('GetTrackStateChunk',await live(),null,32768,false)).out.strNeedBig;
      const fields=[];
      try {
        for(const [key,section] of [['P_MCP_LAYOUT','mcp'],['P_TCP_LAYOUT','tcp']]) {
          const available=await native('ThemeLayout_GetLayout',section,0,null,256);
          const layout=available.out.nameOut || 'SDK audit '+section;
          check(await sdk(api,await live(),key,layout,true),'set a track layout name');
          same((await read(key,0,await live())).text,layout,'actual theme layout name');
          fields.push(key);
        }
        await native('GetSetMediaTrackInfo',await live(),'I_FREEMODE',2);
        await native('GetSetMediaTrackInfo',await live(),'I_NUMFIXEDLANES',4);
        for(const [key,value] of [
          ['P_ICON',directory+'/sdk175-colormap.png'],
          ['P_RAZOREDITS_EXT','1.25 1.75 "" 0.25 0.75'],
          ['GUID','{69D6A93C-23C3-4E39-A194-1020B80A3C4D}'],
        ]) {
          let nativeRazor;
          if(key==='P_RAZOREDITS_EXT') {
            nativeRazor=await reference('probe-audit-track-razor-write');
            check(/^1\.25\d* 1\.75\d* /.test(nativeRazor),'C++ wrote an actual extended Razor range');
            await native(api,await live(),key,'',true);
          }
          check(await sdk(api,await live(),key,value,true),'write '+key);
          const actual=await read(key,0,await live());
          const desired=key==='P_ICON'?value.replaceAll('\\','/'):value;
          const observed=key==='P_ICON'?actual.text.replaceAll('\\','/'):actual.text;
          if(key==='P_RAZOREDITS_EXT') {
            same(observed.trim(),nativeRazor,'extended Razor boundaries match a native SDK write');
          } else same(observed.trim(),desired,'actual SDK property '+key);
          fields.push(key);
        }
        const master=await native('GetMasterTrack',0);
        const expected=await read('P_NAME',1,master);
        const ordinary=(await native('GetSetMediaTrackInfo',await live(),'I_FREEMODE',null));
        await native('GetSetMediaTrackInfo',await live(),'I_FREEMODE',0);
        try {
          const lane=await read('P_LANENAME:0',0,await live());
          same(lane.text,'','ordinary track has no fixed lane name');
        } finally {await native('GetSetMediaTrackInfo',await live(),'I_FREEMODE',ordinary);}
        return {fields,masterName:expected.text};
      } finally {await native('SetTrackStateChunk',await live(),originalTrack,false);}
    });

  for (const [kind,api,temporary] of [
    ['itemtext','GetSetMediaItemInfo_String','{AE486937-BD1A-4B27-87F0-B4EFF26C2BD1}'],
    ['taketext','GetSetMediaItemTakeInfo_String','{E6E15B5E-0DD3-44C2-8D6A-F77D87285252}'],
  ]) await probe('windows-audit-evidence-'+kind+'-guid-write',[api],
    'Verifies a new GUID is visible to the C++ SDK and restores the original GUID.',async sdk=>{
      const current=async()=>{
        const live=await native('GetTrackMediaItem',track,0);
        return kind==='itemtext'?live:await native('GetTake',live,0);
      };
      const saved=(await native(api,await current(),'GUID',null,false)).out.stringNeedBig;
      check(/^\{[\dA-F-]+\}$/i.test(saved),'original object GUID');
      try {
        check(await sdk(api,await current(),'GUID',temporary,true),'write GUID');
        const live=await current();
        const actual=await auditValue(kind,0,128,'GUID',()=>native(api,live,'GUID',null,false),'stringNeedBig',true);
        same(actual.text,temporary,'new GUID is returned by the SDK');
      } finally { await native(api,await current(),'GUID',saved,true); }
      return {written:temporary,restored:true};
    });

  for(const [kind,api] of [['objectstate','GetSetObjectState'],['objectstate2','GetSetObjectState2']])
    await probe('windows-audit-sdk-'+kind,[api],
      'Compares track, item and envelope heap chunks with C++, then checks release and writes.',async sdk=>{
        const envelope=await native('GetFXEnvelope',track,0,0,true);
        const saved=(await native('GetItemStateChunk',item,null,32768,false)).out.strNeedBig;
        const extended=kind==='objectstate2';
        const output=[];
        for(const undo of extended?[false,true]:[false]) {
          const flags=extended?[undo]:[];
          const read=(key,object,owned=false)=>auditValue(kind,+undo,65536,key,async()=>{
            const value=await sdk(api,object,owned?{owned:true}:'',...flags);
            if(!owned) return {out:{text:value}};
            check(value?.allocation && typeof value.text==='string','owned SDK allocation');
            try {
              await native('FreeHeapPtr',value.allocation);
              same(await native('FreeHeapPtr',value.allocation).then(()=>null,e=>e.code),'INVALID_HANDLE','owned chunk is freed once');
              return {out:{text:value.text}};
            } finally { await reaper.native.release(value.allocation).catch(()=>{}); }
          },'text',false);
          for(const [key,object] of [['track',track],['item',item],['envelope',envelope]]) {
            const copy=await read(key,object);
            const owned=await read(key,object,true);
            same(owned.text,copy.text,'heap and copied contents');
            check(copy.bytes>20,'actual host state');
            output.push({undo,key,bytes:copy.bytes,released:true});
          }
          try {
            const write=await sdk(api,item,moveItemChunk(saved),...flags);
            same(write,null,'SDK state write returns a null pointer');
            const edited=await read('item',item);
            check(/^POSITION 0\.625$/m.test(edited.text),'object setter changed item state');
            same(await native('GetMediaItemInfo_Value',item,'D_POSITION'),0.625,'actual position after object write');
          } finally { await native('SetItemStateChunk',item,saved,false); }
        }
        return output;
      });

  for(const [kind,api] of [['objectstate','GetSetObjectState'],['objectstate2','GetSetObjectState2']])
    await probe('windows-audit-evidence-'+kind+'-writes',[api],
      'Checks track and envelope state writes that were missing from the existing item-write comparison.',async sdk=>{
        const extended=kind==='objectstate2';
        const changedName='SDK audit object state track';
        const rows=[];
        for(const undo of extended?[false,true]:[false]) {
          const flags=extended?[undo]:[];
          const read=(key,owner)=>auditValue(kind,+undo,65536,key,async()=>
            ({out:{text:await native(api,owner,'',...flags)}}),'text',false);
          const originalTrack=(await native('GetTrackStateChunk',track,null,32768,false)).out.strNeedBig;
          const updatedTrack=originalTrack.replace(/^NAME .+$/m,'NAME "'+changedName+'"');
          check(updatedTrack!==originalTrack,'track name entry');
          try {
            same(await sdk(api,track,updatedTrack,...flags),null,'SDK track write return');
            const state=await read('track',track);
            check(state.text.includes(changedName),'C++ sees changed track state');
          } finally { await native('SetTrackStateChunk',track,originalTrack,false); }
          const env=await native('GetFXEnvelope',track,0,0,true);
          const originalEnv=(await native('GetEnvelopeStateChunk',env,null,32768,false)).out.strNeedBig;
          const flag=/^VIS ([01])\b/m.exec(originalEnv)?.[1];
          check(flag,'envelope visibility entry');
          const visible=flag==='1'?'0':'1';
          try {
            same(await sdk(api,env,originalEnv.replace(/^VIS [01]\b/m,'VIS '+visible),...flags),
              null,'SDK envelope write return');
            const state=await read('envelope',env);
            same(/^VIS ([01])\b/m.exec(state.text)?.[1],visible,'C++ sees changed envelope visibility');
          } finally { await native('SetEnvelopeStateChunk',env,originalEnv,false); }
          rows.push({undo,trackName:changedName,visible});
        }
        return rows;
      });

  await probe('windows-audit-sdk-author',['GetSetProjectAuthor'],
    'Checks the legacy author setter, current and explicit projects, plus C++ output truncation.',async sdk=>{
      const project=(await native('EnumProjects',-1,null,0)).returnValue;
      const previous=(await native('GetSetProjectAuthor',0,false,null,256)).out.author;
      const author='SDK185 Review Author';
      try {
        await sdk('GetSetProjectAuthor',project,true,author,256);
        const rows=[];
        for(const [explicit,capacity] of [[false,256],[true,256],[true,8]]) {
          const data=await withTextBuffer(capacity,buffer=>auditValue('author',+explicit,capacity,null,
            ()=>sdk('GetSetProjectAuthor',explicit?project:0,false,buffer,capacity),'author',false));
          same(data.text,author.slice(0,capacity-1),'actual project author');
          rows.push({explicit,capacity,bytes:data.bytes});
        }
        return rows;
      } finally { await native('GetSetProjectAuthor',0,true,previous,256); }
    });

  for(const [kind,api] of [['peakex','GetPeakFileNameEx'],['peakex2','GetPeakFileNameEx2']])
    await probe('windows-audit-sdk-'+kind,[api],
      'Compares cache naming in read and write mode with the native SDK, including custom extensions and a short buffer.',async sdk=>{
        const fixture=await audioTake(target);
        try {
          const custom=kind==='peakex2';
          const path=directory+'/source.wav';
          const results=[];
          for(const [write,capacity,extension] of [[false,4096,'.reapeaks'],[true,4096,custom?'.sdk195peaks':'.reapeaks'],
                                                     [true,8,custom?'.sdk195peaks':'.reapeaks']]) {
            const data=await withTextBuffer(capacity,buffer=>auditValue(kind,+write,capacity,extension,
              ()=>sdk(api,path,buffer,capacity,write,...(custom?[extension]:[])),'buf',false));
            check(capacity===8 ? data.bytes===7 : data.text.endsWith(extension),'expected writable peak path or short output');
            results.push({write,capacity,extension,...data});
          }
          return results;
        } finally { await native('DeleteTrackMediaItem',target,fixture.item); }
      });

  await probe('windows-audit-evidence-peakex2-suffix',['GetPeakFileNameEx2'],
    'Checks custom read and default write suffixes against the native SDK.',async sdk=>{
      const fixture=await audioTake(target);
      const path=directory+'/source.wav';
      const results=[];
      try {
        for(const [write,extension] of [[false,'.sdk195peaks'],[true,'.reapeaks']]) {
          const capacity=4096;
          const data=await withTextBuffer(capacity,buffer=>auditValue('peakex2',+write,capacity,extension,
            ()=>sdk('GetPeakFileNameEx2',path,buffer,capacity,write,extension),'buf',false));
          check(data.text.endsWith(extension),'host used requested suffix');
          results.push({write,extension,text:data.text});
        }
        return results;
      } finally { await native('DeleteTrackMediaItem',target,fixture.item); }
    });

  for(const [kind,api] of [['projectname','GetProjectName'],['projectpath','GetProjectPath'],['projectpathex','GetProjectPathEx']])
    await probe('windows-audit-sdk-'+kind,[api],
      'Compares a saved project and configured recording path with the SDK, with both full and short output.',async (sdk,mode)=>{
        const filename='SDK195-project-'+mode+'.rpp';
        await native('Main_SaveProjectEx',0,directory+'/'+filename,8);
        const project=(await native('EnumProjects',-1,null,0)).returnValue;
        const previous=(await native('GetSetProjectInfo_String',0,'RECORD_PATH',null,false)).out.valuestrNeedBig;
        try {
          const isName=kind==='projectname';
          const path=kind==='projectpath';
          if(!isName) check(await native('GetSetProjectInfo_String',0,'RECORD_PATH','sdk195-recordings',true),'set relative recording path');
          const observations=[];
          for(const [explicit,capacity] of path?[[false,4096],[false,8]]:[[false,4096],[true,4096],[true,8]]) {
            const data=await withTextBuffer(capacity,buffer=>auditValue(kind,+explicit,capacity,null,
              ()=>sdk(api,...(path?[]:[explicit?project:0]),buffer,capacity),'bufOut',false));
            check(capacity===8 ? data.bytes===7 : data.text.endsWith(isName?filename:'sdk195-recordings'),
              'positive project value and bounded output');
            observations.push({explicit,capacity,bytes:data.bytes,text:data.text});
          }
          return observations;
        } finally {
          if(kind!=='projectname') await native('GetSetProjectInfo_String',0,'RECORD_PATH',previous,true);
        }
      });

  await probe('windows-audit-sdk-extstate',['GetProjExtState'],
    'Checks a stored 90,000-byte value, a short output and a missing key against the C++ SDK.',async (sdk,mode)=>{
      const section='SDK195_EXT_'+mode;
      const value='REAWEB195-'.repeat(9000);
      await native('SetProjExtState',0,section,'PAYLOAD',value);
      try {
        const results=[];
        for(const [variant,capacity] of [[0,100000],[0,9],[1,32]]) {
          const data=await withTextBuffer(capacity,buffer=>auditValue('extstate',variant,capacity,section,
            ()=>sdk('GetProjExtState',0,section,variant?'MISSING':'PAYLOAD',buffer,capacity),'valOutNeedBig',true));
          same(data.text,variant?'':value.slice(0,capacity-1),'stored extension-state bytes');
          check(variant ? data.status===0 : data.status>0,'extension-state result');
          results.push({variant,capacity,status:data.status,bytes:data.bytes});
        }
        return results;
      } finally { await native('SetProjExtState',0,section,'PAYLOAD',''); }
    });

  await probe('windows-audit-sdk-autoitem',['GetSetAutomationItemInfo_String'],
    'Writes the pool name and pool extension data and compares the actual SDK readback on pooled instances.',async (sdk,mode)=>{
      const envelope=await native('GetFXEnvelope',track,0,0,true);
      const state=(await native('GetEnvelopeStateChunk',envelope,null,32768,false)).out.strNeedBig;
      try {
        const first=await native('InsertAutomationItem',envelope,-1,0,1);
        const pool=await native('GetSetAutomationItemInfo',envelope,first,'D_POOL_ID',0,false);
        const sibling=await native('InsertAutomationItem',envelope,pool,1,1);
        check(first>=0 && sibling===first+1,'two pooled automation items');
        const results=[];
        for(const [field,value] of [['P_POOL_NAME','SDK195-'+mode],['P_POOL_EXT:SDK195','pool-data-'+mode]]) {
          check(await sdk('GetSetAutomationItemInfo_String',envelope,first,field,value,true),'write pool field');
          const observed=await auditValue('autoitem',sibling,4096,field,
            ()=>sdk('GetSetAutomationItemInfo_String',envelope,sibling,field,null,false),'valuestrNeedBig',true);
          check(observed.status===1 && observed.text===value,'both instances see the same pool data');
          results.push({field,...observed});
        }
        return results;
      } finally { await native('SetEnvelopeStateChunk',envelope,state,false); }
    });

  await probe('windows-audit-sdk-envinfo',['GetSetEnvelopeInfo_String'],
    'Writes and restores each documented envelope flag and extension data, checking the C++ SDK readback.',async sdk=>{
      const api='GetSetEnvelopeInfo_String';
      const env=await native('GetFXEnvelope',track,0,0,true);
      const results=[];
      for(const field of ['ACTIVE','ARM','VISIBLE','SHOWLANE','P_EXT:SDK195','GUID']) {
        const read=()=>auditValue('envinfo',0,4096,field,()=>sdk(api,env,field,null,false),'stringNeedBig',true);
        const saved=(await native(api,env,field,null,false)).out.stringNeedBig ?? '';
        if(field==='GUID') {
          const data=await read();
          check(data.status===1 && /^\{[\dA-F-]+\}$/i.test(data.text),'C++ envelope GUID');
          results.push({field,status:data.status});
          continue;
        }
        const value=field.startsWith('P_EXT:') ? 'sdk195-envelope-data' : saved==='1'?'0':'1';
        try {
          check(await sdk(api,env,field,value,true),'set envelope field '+field);
          const data=await read();
          same([data.status,data.text],[1,value],'host observes envelope change '+field);
          results.push({field,value});
        } finally { await native(api,env,field,saved,true); }
      }
      return results;
    });

  for(const [kind,api] of [['envstate','GetSetEnvelopeState'],['envstate2','GetSetEnvelopeState2']])
    await probe('windows-audit-sdk-'+kind,[api],
      'Compares legacy chunk reads and writes with the C++ SDK and restores envelope visibility.',async sdk=>{
        const env=await native('GetFXEnvelope',track,0,0,true);
        const capacity=32768;
        const saved=(await native('GetEnvelopeStateChunk',env,null,capacity,false)).out.strNeedBig;
        const extended=kind==='envstate2';
        const args=undo=>extended?[undo]:[];
        const read=(undo,size)=>withTextBuffer(size,buffer=>auditValue(kind,+undo,size,null,
          ()=>sdk(api,env,buffer,size,...args(undo)),'str',true));
        const observations=[];
        for(const undo of extended?[false,true]:[false]) {
          const initial=await read(undo,capacity);
          check(initial.status===1 && /^<.*ENV/m.test(initial.text),'full native envelope chunk');
          const original=/^VIS ([01])\b/m.exec(initial.text);
          check(original,'envelope visibility line');
          const visible=original[1]==='1'?'0':'1';
          const edited=initial.text.replace(original[0],'VIS '+visible);
          try {
            const write=await sdk(api,env,edited,capacity,...args(undo));
            same(write.returnValue,true,'legacy SDK chunk write');
            const live=await read(undo,capacity);
            same(/^VIS ([01])\b/m.exec(live.text)?.[1],visible,'legacy SDK applied the state');
            const short=await read(undo,8);
            check(short.bytes<live.bytes,'short legacy output');
            observations.push({undo,full:live.bytes,short:short.bytes,visible});
          } finally { await native('SetEnvelopeStateChunk',env,saved,false); }
        }
        return observations;
      });

  await probe('windows-audit-sdk-state-read-only',['GetSetEnvelopeState','GetSetEnvelopeState2'],
    'Checks empty document buffers under state-read access and denies nonempty replacements without write grants.',async sdk=>{
      const env=await native('GetFXEnvelope',track,0,0,false);
      const capacity=32768;
      const observations=[];
      for(const [kind,api,flags] of [['envstate','GetSetEnvelopeState',[]],['envstate2','GetSetEnvelopeState2',[true]]]) {
        const saved=await withTextBuffer(capacity,buffer=>auditValue(kind,+Boolean(flags[0]),capacity,null,
          ()=>sdk(api,env,buffer,capacity,...flags),'str',true));
        check(saved.status===1 && saved.bytes>8,'read with an empty document buffer');
        const replacement=saved.text.replace(/^VIS [01]/m,value=>value.endsWith('0')?'VIS 1':'VIS 0');
        check(replacement!==saved.text,'nonempty replacement requests a real change');
        const buffer=await native('realloc_cmd_register_buf',[...bytesFor(replacement),0],capacity);
        try {
          for(const input of [replacement,buffer]) {
            const code=await sdk(api,env,input,capacity,...flags).then(()=>null,error=>error.code);
            same(code,'PERMISSION_DENIED','nonempty replacement requires write and file I/O access');
          }
          const current=await sdk(api,env,null,capacity,...flags);
          same(current.out.str,saved.text,'state remains unchanged');
          observations.push({api,bytes:saved.bytes,denied:2});
        } finally { await native('realloc_cmd_clear',buffer); }
      }
      return observations;
    });

  const sdkTextReference=async (kind,index,capacity)=>{
    const result=await reference(`probe-audit-sdk-text ${kind} ${index} ${capacity}`);
    if(result==='unterminated') blocked('The SDK did not terminate its output within the requested capacity.');
    return result.split(' ').map(Number);
  };
  const sdkText=async (sdk,api,args,field,kind,index,capacity,hasStatus=false)=>{
    const expected=await sdkTextReference(kind,index,capacity);
    const buffer=await native('realloc_cmd_register_buf',[],capacity);
    try {
      const observed=await sdk(api,...args,buffer,capacity);
      const text=observed.out?.[field] ?? '';
      const bytes=bytesFor(text);
      const status=hasStatus ? Number(observed.returnValue) : 1;
      same([status,bytes.length,hashBytes(bytes)],expected,'SDK status and exact output bytes');
      if(status) {
        same(await native('method',buffer,'ReadBytes',0,bytes.length+1),[...bytes,0],'document buffer writeback');
      }
      return {index,capacity,status,text,bytes:bytes.length};
    } finally { await native('realloc_cmd_clear',buffer); }
  };

  for(const [kind,api,field,wave,midi] of [
    ['sourcefile','GetMediaSourceFileName','filenamebufOut',/source\.wav$/i,/^$/],
    ['sourcetype','GetMediaSourceType','typebufOut',/^WAVE$/,/^MIDI$/],
  ]) await probe('windows-audit-sdk-'+kind,[api],
    'Compares WAV, in-project MIDI and short output with direct Windows SDK calls.',async sdk=>{
      const audio=await audioTake(target);
      try {
        const wavSource=await native('GetMediaItemTake_Source',audio.take);
        const midiSource=await native('GetMediaItemTake_Source',take);
        const a=await sdkText(sdk,api,[wavSource],field,kind,1,4096);
        const b=await sdkText(sdk,api,[midiSource],field,kind,0,256);
        const c=await sdkText(sdk,api,[wavSource],field,kind,1,3);
        check(wave.test(a.text) && midi.test(b.text) && c.bytes<a.bytes,'positive WAV/MIDI reference');
        return [a,b,c];
      } finally { await native('DeleteTrackMediaItem',target,audio.item); }
    });

  await probe('windows-audit-sdk-parentsource',['GetMediaSourceParent'],
    'Checks the actual WAVE parent of a reverse SECTION and the borrowed handle lifetime.',async sdk=>{
      const audio=await audioTake(target);
      let deleted=false;
      try {
        const chunk=(await native('GetItemStateChunk',audio.item,null,65536,false)).out.strNeedBig;
        const section=chunk.replace(/([ \t]*)(<SOURCE WAVE[\s\S]*?\n[ \t]*>)/,
          '$1<SOURCE SECTION\nLENGTH 0.25\nSTARTPOS 0.125\nMODE 2\nOVERLAP 0.01\n$2\n$1>');
        check(section!==chunk && await native('SetItemStateChunk',audio.item,section,false),'reverse SECTION source');
        const live=await native('GetActiveTake',audio.item);
        const source=await native('GetMediaItemTake_Source',live);
        const parent=await sdk('GetMediaSourceParent',source);
        check(parent?.handle && parent.handle!==source.handle,'live SDK parent handle');
        const type=await sdkText(native,'GetMediaSourceType',[parent],'typebufOut','parenttype',1,32);
        const file=await sdkText(native,'GetMediaSourceFileName',[parent],'filenamebufOut','parentfile',1,4096);
        check(type.text==='WAVE' && /source\.wav$/i.test(file.text),'real WAVE parent contents');
        same(await sdk('GetMediaSourceParent',parent),null,'root has no parent');
        deleted=await native('DeleteTrackMediaItem',target,audio.item);
        check(deleted,'delete owner');
        let stale=false;
        try { await native('GetMediaSourceType',parent,null,32); }
        catch(error) { stale=error.code==='INVALID_HANDLE' || /INVALID_HANDLE|stale/i.test(String(error)); }
        check(stale,'borrowed parent expires with its owner');
        return {type:type.text,filename:file.text,rootAbsent:true,stale};
      } finally { if(!deleted) await native('DeleteTrackMediaItem',target,audio.item); }
    });

  for(const [kind,api,countApi] of [
    ['midiin','GetMIDIInputName','GetNumMIDIInputs'],
    ['midiinraw','GetMIDIInputNameNoAlias','GetNumMIDIInputs'],
    ['midiout','GetMIDIOutputName','GetNumMIDIOutputs'],
    ['midioutraw','GetMIDIOutputNameNoAlias','GetNumMIDIOutputs'],
  ]) await probe('windows-audit-sdk-'+kind,[api],
    'Compares an actual Windows MIDI device and an unavailable index at SDK buffer capacities.',async sdk=>{
      const count=await native(countApi);
      let device=-1;
      for(let i=0;i<count;++i) {
        if((await sdkTextReference(kind,i,256))[0]===1) { device=i; break; }
      }
      if(device<0) blocked('No connected Windows MIDI device in this direction.');
      const a=await sdkText(sdk,api,[device],'nameout',kind,device,256,true);
      const b=await sdkText(sdk,api,[device],'nameout',kind,device,5,true);
      const c=await sdkText(sdk,api,[count+1],'nameout',kind,count+1,256,true);
      check(a.status && a.bytes>4 && b.status && b.bytes<a.bytes && !c.status,'actual device, truncated name and absent index');
      return [a,b,c];
    });

  await probe('windows-audit-sdk-mouse',['GetMouseModifier'],
    'Compares a real mouse action assignment and its click behavior modifier bits.',async sdk=>{
      const context='MM_CTX_ITEM_CLK';
      const current=async flag=>(await native('GetMouseModifier',context,flag,null,256)).out.actionOut;
      const previous=await current(0), previousFlags=await current(1024);
      try {
        await native('SetMouseModifier',context,0,'40001 c');
        await native('SetMouseModifier',context,1024,'3');
        const a=await sdkText(sdk,'GetMouseModifier',[context,0],'actionOut','mouse',0,256);
        const b=await sdkText(sdk,'GetMouseModifier',[context,1024],'actionOut','mouse',1024,256);
        check(/^40001(?: c)?$/.test(a.text) && b.text==='3','host reports assignment and click flags');
        return [a,b];
      } finally {
        await native('SetMouseModifier',context,0,previous);
        if(previousFlags) await native('SetMouseModifier',context,1024,previousFlags);
      }
    });

  await probe('windows-audit-evidence-mouse-action-forms',['GetMouseModifier'],
    'Checks a mouse modifier ID and a named action against the native SDK.',async sdk=>{
      const results=[];
      for(const [context,kind,action,pattern] of [
        ['MM_CTX_ITEM','mousedrag','1 m',/^1(?: m)?$/],
        ['MM_CTX_ITEM_CLK','mouse','_REAWEBSDKFIXTUREACTION',/^_REAWEBSDKFIXTUREACTION(?: c)?$/i],
      ]) {
        const previous=(await native('GetMouseModifier',context,0,null,256)).out.actionOut;
        try {
          await native('SetMouseModifier',context,0,action);
          const result=await sdkText(sdk,'GetMouseModifier',[context,0],'actionOut',kind,0,256);
          check(pattern.test(result.text),'actual SDK action form for '+context+' '+result.text);
          results.push({context,text:result.text});
        } finally { await native('SetMouseModifier',context,0,previous); }
      }
      return results;
    });

  await probe('windows-audit-sdk-peakname',['GetPeakFileName'],
    'Compares the SDK-generated cache path for a real file and the result with a small buffer.',async sdk=>{
      const audio=await audioTake(target);
      try {
        const file=directory+'/source.wav';
        const a=await sdkText(sdk,'GetPeakFileName',[file],'bufOut','peakname',1,4096);
        const b=await sdkText(sdk,'GetPeakFileName',[file],'bufOut','peakname',1,8);
        check(/\.reapeaks$/i.test(a.text) && b.bytes<a.bytes,'SDK-generated peak cache path');
        return [a,b];
      } finally { await native('DeleteTrackMediaItem',target,audio.item); }
    });

  const objectText=async (kind,capacity,flags,invoke,output)=>{
    const direct=await reference(`probe-audit-object-text ${kind} ${capacity} ${flags}`);
    if(direct==='overflow') blocked('The SDK exceeded the declared output buffer capacity.');
    const expected=direct.split(' ').map(Number);
    const data=await invoke();
    const text=data.out?.[output] ?? '';
    const bytes=bytesFor(text);
    same([+data.returnValue,bytes.length,hashBytes(bytes)],expected,'SDK output length, digest and status');
    return {status:data.returnValue,text,bytes};
  };

  for(const [kind,api] of [['envname','GetEnvelopeName'],['envchunk','GetEnvelopeStateChunk'],['itemchunk','GetItemStateChunk']])
    await probe('windows-audit-object-text-'+kind,[api],
      'Compares the actual SDK text at full capacity and with a bounded document-owned buffer.',async sdk=>{
        const nameOnly=kind==='envname';
        const object=kind==='itemchunk' ? item : await native('GetFXEnvelope',track,0,0,true);
        const row=[];
        for(const [capacity,flag] of nameOnly ? [[256,0],[6,0]] : [[32768,0],[32768,1],[8,0]]) {
          const buffer=await native('realloc_cmd_register_buf',[],capacity);
          const args=[object,buffer,capacity];
          if(!nameOnly) args.push(Boolean(flag));
          try {
            const out=await objectText(kind,capacity,flag,()=>sdk(api,...args),nameOnly?'bufOut':'strNeedBig');
            if(out.status) {
              const head=Array.from(out.bytes.slice(0,Math.min(out.bytes.length,8)));
              same(await native('method',buffer,'ReadBytes',0,head.length),head,'bytes written to managed buffer');
              same(await native('method',buffer,'ReadBytes',out.bytes.length,1),[0],'SDK terminator');
            }
            row.push({capacity,undo:Boolean(flag),status:out.status,bytes:out.bytes.length});
          } finally { await native('realloc_cmd_clear',buffer); }
        }
        check(row[0].status && row[0].bytes>0,'positive native object text');
        return row;
      });

  const toolbar=['toolbar_save','toolbar_open','toolbar_revert','toolbar_new','toolbar_projectsettings','toolbar_undo','toolbar_redo'];
  const iconDimensions=snapshot=>toolbar.flatMap(key=>[snapshot[key]?.width??0,snapshot[key]?.height??0]);
  await probe('windows-audit-icon-scaled-skin-snapshot',['GetIconThemePointerForDPI'],
    'Compares a grouped snapshot of the verified button fields at native DPI.',async sdk=>{
      const rows=[];
      for(const dpi of [256,384]) {
        const result=await sdk('GetIconThemePointerForDPI',{name:null,mode:'skins'},dpi);
        for(const [button,state,index] of [['toolbar_grid',1,12],['transport_play',0,26],['toolbar_envitemlock',1,10]]) {
          const [, ...expected]=(await reference(`probe-audit-icon-theme scaled-skin ${index} ${dpi}`)).trim().split(/\s+/).map(Number);
          const value=result[button][state];
          const dims=image=>[image?.width??0,image?.height??0];
          same([+value.single,value.flags,...value.mainInsets,...value.overlayInsets,...dims(value.image),...dims(value.overlay)],
            expected,'native button fields for grouped DPI query');
          rows.push({dpi,button,image:value.image});
        }
      }
      check(rows.every(row=>row.image?.width>0),'grouped snapshot contains real SDK images');
      return rows;
    });

  for(const api of ['GetIconThemeStruct','GetIconThemePointer','GetIconThemePointerForDPI']) {
    await probe('windows-audit-icon-owned-layer-'+api,[api],
      'Compares an independently owned skin-layer bitmap with all native pixels.',async sdk=>{
        const structure=api==='GetIconThemeStruct',scaled=api==='GetIconThemePointerForDPI';
        const dpi=scaled?384:256;
        const raw=(await reference(`probe-audit-icon-theme ${scaled?'scaled-pixels':'button-pixels'} 12 ${dpi}`)).trim().split(/\s+/).map(Number);
        const query={button:'toolbar_grid',state:1,mode:'skinBitmap'};
        const ask=async layer=>{
          const value=await sdk(api,{...query,layer},...(scaled?[dpi]:[]));
          if(structure) same(value.out.szOut,raw[0],'same native structure size');
          return (structure?value.returnValue:value).bitmap;
        };
        const bitmap=await ask('image');
        check(bitmap?.handle,'owned full bitmap returned');
        const handle={handle:bitmap.handle};
        try {
          const pixels=await native('method',handle,'ReadPixels',0,0,bitmap.width,bitmap.height);
          same([bitmap.width,bitmap.height,bitmapDigest(pixels)],[raw[1],raw[2],raw[5]],'native layer dimensions and all pixels');
          check(pixels.length===bitmap.width*bitmap.height,'copy contains full pixel extent');
          const overlay=await ask('overlay');
          if(overlay?.handle) {
            const overlayHandle={handle:overlay.handle};
            try {
              const pixels=await native('method',overlayHandle,'ReadPixels',0,0,overlay.width,overlay.height);
              same([overlay.width,overlay.height,bitmapDigest(pixels)],[raw[6],raw[7],raw[10]],'all overlay pixels');
            } finally {await reaper.native.release(overlayHandle);}
          } else same(raw.slice(6,8),[0,0],'SDK overlay state');
          return {dpi,width:bitmap.width,height:bitmap.height,overlay:raw[6]>0};
        } finally {await reaper.native.release(handle);}
      });
  }

  for(const api of ['GetIconThemeStruct','GetIconThemePointer','GetIconThemePointerForDPI']) {
    await probe('windows-audit-icon-positive-overlay-'+api,[api],
      'Copies a populated overlay from the official REAPER 6 theme and reads it after a theme change.',async sdk=>{
        if(!(await reaper.fs.stat('sdk-other.ReaperThemeZip')).exists) blocked('The official alternate theme is unavailable.');
        const original=await native('GetLastColorThemeFile');
        const fallback=original||directory+'/sdk-default.ReaperThemeZip';
        const structure=api==='GetIconThemeStruct', scaled=api==='GetIconThemePointerForDPI';
        const dpi=scaled?384:256;
        let bitmap, restored=false;
        try {
          check(await native('OpenColorThemeFile',directory+'/sdk-other.ReaperThemeZip'),'load official REAPER 6 theme');
          let state, raw;
          for(let i=0;i<5;i++) {
            const numbers=(await reference(`probe-audit-icon-theme ${scaled?'scaled-pixels':'button-pixels'} ${32+i} ${dpi}`))
              .trim().split(/\s+/).map(Number);
            if(numbers[6]>0) { state=i; raw=numbers; break; }
          }
          check(raw,'official track-automation overlay is populated');
          const result=await sdk(api,{button:'track_envmode',state,mode:'skinBitmap',layer:'overlay'},...(scaled?[dpi]:[]));
          bitmap=(structure?result.returnValue:result).bitmap;
          if(structure) same(result.out.szOut,raw[0],'native structure size');
          check(bitmap?.handle,'overlay copied into an owned bitmap');
          same([bitmap.width,bitmap.height],raw.slice(6,8),'overlay extent');
          check(await native('OpenColorThemeFile',fallback),'restore the initial theme');
          restored=true;
          const pixels=await native('method',{handle:bitmap.handle},'ReadPixels',0,0,bitmap.width,bitmap.height);
          same(bitmapDigest(pixels),raw[10],'full native overlay pixels after theme reload');
          return {state,dpi,width:bitmap.width,height:bitmap.height,digest:raw[10]};
        } finally {
          if(bitmap?.handle) await reaper.native.release({handle:bitmap.handle});
          if(!restored) await native('OpenColorThemeFile',fallback);
        }
      });
  }

  for(const api of ['GetIconThemeStruct','GetIconThemePointer','GetIconThemePointerForDPI']) {
    await probe('windows-audit-icon-track-controls-'+api,[api],
      'Compares populated track controls from the expanded icon prefix.',async sdk=>{
        const structure=api==='GetIconThemeStruct', scaled=api==='GetIconThemePointerForDPI';
        const dpi=scaled?4096:256;
        const observations=[];
        for(const [button,index,state] of [['track_phase',48,0],['track_recarm',65,1],['track_mute',68,0],['item_fx',81,0]]) {
          const raw=(await reference(`probe-audit-icon-theme ${scaled?'scaled-pixels':'button-pixels'} ${index} ${dpi}`)).trim().split(/\s+/).map(Number);
          if(!raw[1]) continue;
          const response=await sdk(api,{button,state,mode:'skinBitmap',layer:'image'},...(scaled?[dpi]:[]));
          const bitmap=(structure?response.returnValue:response).bitmap;
          check(bitmap?.handle,'host supplied a bitmap for '+button);
          const owned={handle:bitmap.handle};
          try {
            same([bitmap.width,bitmap.height],raw.slice(1,3),'matching original dimensions');
            let digest=2166136261;
            for(let y=0;y<bitmap.height;y+=Math.max(1,Math.floor(8192/bitmap.width))) {
              const h=Math.min(bitmap.height-y,Math.max(1,Math.floor(8192/bitmap.width)));
              const rows=await native('method',owned,'ReadPixels',0,y,bitmap.width,h);
              for(const pixel of rows) digest=Math.imul(digest^pixel,16777619)>>>0;
            }
            same(digest,raw[5],'C++ pixels');
            observations.push({button,state,width:bitmap.width,height:bitmap.height,digest});
          } finally { await reaper.native.release(owned); }
        }
        check(observations.length>=2,'populated track button positive controls');
        return {dpi,observations};
      });
  }

  for(const api of ['GetIconThemeStruct','GetIconThemePointer','GetIconThemePointerForDPI']) {
    await probe('windows-audit-icon-mixer-controls-'+api,[api],
      'Compares copied mixer controls with native bitmap contents.',async sdk=>{
        const structure=api==='GetIconThemeStruct', scaled=api==='GetIconThemePointerForDPI';
        const dpi=scaled?384:256, observed=[];
        const anchors=await reference('probe-audit-icon-theme mixer-anchors all 256');
        for(const [button,index,state] of [['mcp_phase',88,0],['mcp_recarm',99,1],['mcp_mute',105,0],['mcp_solo',108,1]]) {
          const raw=(await reference(`probe-audit-icon-theme ${scaled?'scaled-pixels':'button-pixels'} ${index} ${dpi}`))
            .trim().split(/\s+/).map(Number);
          if(!raw[1]) continue;
          const result=await sdk(api,{button,state,mode:'bitmap'},...(scaled?[dpi]:[]))
            .catch(error=>{ throw Error(error.message+' · '+anchors); });
          const bitmap=(structure?result.returnValue:result).bitmap;
          check(bitmap?.handle,'native mixer image copied');
          if(structure) same(result.out.szOut,raw[0],'struct size');
          const owned={handle:bitmap.handle};
          try {
            const pixels=await native('method',owned,'ReadPixels',0,0,bitmap.width,bitmap.height);
            same([bitmap.width,bitmap.height,bitmapDigest(pixels)],[raw[1],raw[2],raw[5]],'native pixels');
            observed.push({button,digest:raw[5]});
          } finally { await reaper.native.release(owned); }
        }
        check(observed.length>=2,'real mixer images');
        return {dpi,observed};
      });
  }

  for(const [index,api] of ['GetIconThemePointer','GetIconThemePointerForDPI'].entries()) {
    await probe('windows-audit-icon-text-'+api,[api],
      'Passes exact C strings for names rejected by the old identifier check.',async sdk=>{
        const expected=(await reference('probe-audit-icon-text four')).trim().split(/\s+/).map(Number);
        check(expected.length===8,'native lookup table');
        const names=['','toolbar save','\u8f68\u9053','r'.repeat(120)];
        const present=[];
        for(const [n,name] of names.entries()) {
          const result=await sdk(api,name,...(index?[384]:[]));
          same(Boolean(result),Boolean(expected[2*n+index]),'native icon presence for '+name);
          present.push(Boolean(result));
        }
        return {present};
      });
  }

  await probe('windows-audit-icon-single-button',['GetIconThemeStruct'],
    'Copies a verified single-state control and reads its SDK skin metadata.',async sdk=>{
      const button='toolbar_save', state=0;
      const [bytes,single,flags,...metadata]=(await reference('probe-audit-icon-theme button-skin 0 256')).trim().split(/\s+/).map(Number);
      const expected=(await reference('probe-audit-icon-theme named-full toolbar_save 256')).trim().split(/\s+/).map(Number);
      const {returnValue:value,out}=await sdk('GetIconThemeStruct',{button,state,mode:'skin'});
      const {skin}=value;
      same([out.szOut,Number(skin.single),skin.flags,...skin.mainInsets,...skin.overlayInsets,
        skin.image.width,skin.image.height,skin.overlay?.width??0,skin.overlay?.height??0],
        [bytes,single,flags,...metadata],'matching native skin metadata');
      const {returnValue:{bitmap}}=await sdk('GetIconThemeStruct',{button,state,mode:'bitmap'});
      const owned={handle:bitmap?.handle};
      try {
        check(owned.handle&&expected.length===5,'full native bitmap');
        const pixels=await native('method',owned,'ReadPixels',0,0,bitmap.width,bitmap.height);
        const digest=bitmapDigest(pixels);
        same([bitmap.width,bitmap.height,bitmap.width,bitmap.height,digest],expected,'matching native pixels');
        return {button,state,width:bitmap.width,height:bitmap.height,digest};
      } finally { if(owned.handle) await reaper.native.release(owned); }
    });

  await probe('windows-audit-icon-large-dpi',['GetIconThemePointerForDPI'],
    'Compares a complete owned icon at an SDK scale greater than the old ceiling.',async sdk=>{
      const expected=(await reference('probe-audit-icon-theme scaled-full toolbar_save 8192')).trim().split(/\s+/).map(Number);
      check(expected.length===5&&expected[0]>0&&expected[1]>0,'native icon loaded');
      const response=await sdk('GetIconThemePointerForDPI',{name:'toolbar_save',mode:'bitmap'},8192);
      const bitmap=response?.bitmap;
      check(bitmap?.handle,'owned icon');
      const owned={handle:bitmap.handle};
      try {
        let digest=2166136261;
        const step=Math.max(1,Math.floor(8192/bitmap.width));
        for(let y=0;y<bitmap.height;y+=step) {
          const pixels=await native('method',owned,'ReadPixels',0,y,bitmap.width,Math.min(step,bitmap.height-y));
          for(const pixel of pixels) digest=Math.imul(digest^pixel,16777619)>>>0;
        }
        same([bitmap.width,bitmap.height,digest],[expected[0],expected[1],expected[4]],'exact SDK bitmap');
        return {dpi:8192,width:bitmap.width,height:bitmap.height,digest};
      } finally { await reaper.native.release(owned); }
    });

  const compareIcon=(actual,referenceResult)=>{
    if(referenceResult==='absent') { same(actual,null,'missing icon'); return null; }
    check(actual?.present,'named SDK icon exists');
    if(referenceResult==='present') return {present:true};
    const {width,height,preview}=actual.bitmap;
    same([width,height,preview.width,preview.height,hashBytes(preview.pixels)],referenceResult.split(' ').map(Number),
      'icon dimensions and native sampled pixels');
    return {width,height,pixels:preview.pixels.length};
  };

  for(const api of ['GetIconThemeStruct','GetIconThemePointer','GetIconThemePointerForDPI']) {
    await probe('windows-audit-icon-skin-preview-'+api,[api],
      'Compares sampled skin pixels for verified native button states.',async sdk=>{
        const structure=api==='GetIconThemeStruct',scaled=api==='GetIconThemePointerForDPI';
        const observations=[];
        for(const dpi of scaled?[256,384]:[256]) {
          const args=scaled?[dpi]:[];
          const cases=structure?[[{button:'toolbar_grid',state:1},12],[{button:'transport_play',state:0},26]]:
            [[{name:'toolbar_save'},0],[{button:'toolbar_grid',state:1},12]];
          for(const [query,index] of cases) {
            const [size,...expected]=(await reference(`probe-audit-icon-theme ${scaled?'scaled-thumb':'button-thumb'} ${index} ${dpi}`)).trim().split(/\s+/).map(Number);
            const result=await sdk(api,{...query,mode:'skinPreview'},...args);
            if(structure) same(result.out.szOut,size,'native structure extent');
            const skin=(structure?result.returnValue:result).skin;
            const sample=bitmap=>bitmap?[bitmap.width,bitmap.height,bitmap.preview.width,bitmap.preview.height,
              bitmapDigest(bitmap.preview.pixels)]:[0,0,0,0,0];
            const image=sample(skin.image),overlay=sample(skin.overlay);
            same([...image,...overlay],expected,'C++ bitmap dimensions, samples and null overlays');
            observations.push({dpi,index,image,overlay});
          }
        }
        check(observations.some(row=>row.image[0]>0),'live theme pixels');
        return observations;
      });
    await probe('windows-audit-icon-skin-'+api,[api],
      'Compares skin metadata, dimensions and insets with the native button structure.',async sdk=>{
        const structure=api==='GetIconThemeStruct',scaled=api==='GetIconThemePointerForDPI';
        const observations=[];
        for(const dpi of scaled?[256,384]:[256]) {
          const args=scaled?[dpi]:[];
          for(const [query,index] of structure?
            [[{button:'toolbar_grid',state:1},12],[{button:'transport_play',state:0},26]]:
            [[{name:'toolbar_save'},0],[{button:'toolbar_grid',state:1},12]]) {
            const [size,...expected]=(await reference(`probe-audit-icon-theme ${scaled?'scaled-skin':'button-skin'} ${index} ${dpi}`)).trim().split(/\s+/).map(Number);
            let skin;
            if(structure) {
              const result=await sdk(api,'skins');
              same(result.out.szOut,size,'theme structure extent');
              skin=result.returnValue[query.button][query.state];
            } else skin=(await sdk(api,{...query,mode:'skin'},...args)).skin;
            const sizeOf=bitmap=>[bitmap?.width??0,bitmap?.height??0];
            same([+skin.single,skin.flags,...skin.mainInsets,...skin.overlayInsets,...sizeOf(skin.image),...sizeOf(skin.overlay)],
              expected,'native skin layout and values');
            observations.push({dpi,index,image:skin.image,overlay:skin.overlay,flags:skin.flags});
          }
        }
        check(observations.some(row=>row.image?.width>0),'live native theme image');
        return observations;
      });
  }

  for(const api of ['GetIconThemeStruct','GetIconThemePointer','GetIconThemePointerForDPI']) {
    await probe('windows-audit-extra-icon-states-'+api,[api],
      'Compares additional envelope-lock and transport sync and record states with C++.',async sdk=>{
        const structure=api==='GetIconThemeStruct',scaled=api==='GetIconThemePointerForDPI';
        const groups=[['toolbar_envitemlock',9],['transport_play_sync',40],['transport_rec_loop',42],['transport_rec_item',44]];
        const rows=[];
        for(const dpi of scaled?[256,384]:[256]) {
          const theme=structure?(await sdk(api,'buttons')).returnValue:null;
          for(const [button,first] of groups) for(let state=0;state<2;++state) {
            const raw=await reference(`probe-audit-icon-theme ${scaled?'scaled-index':'button-index'} ${first+state} ${dpi}`);
            if(raw==='absent') {
              const actual=structure?theme[button][state]:await sdk(api,{button,state},...(scaled?[dpi]:[]));
              same(actual,null,'SDK state has no image');
              continue;
            }
            const [w,h,digest]=raw.trim().split(/\s+/).map(Number);
            if(structure) same([theme[button][state].width,theme[button][state].height],[w,h],'SDK dimensions');
            else {
              const result=await sdk(api,{button,state,mode:'bitmap'},...(scaled?[dpi]:[]));
              const bitmap={handle:result.bitmap.handle};
              try {
                const pixels=await native('method',bitmap,'ReadPixels',0,0,w,h);
                same([result.bitmap.width,result.bitmap.height,bitmapDigest(pixels)],[w,h,digest],'SDK dimensions and pixels');
              } finally { await reaper.native.release(bitmap); }
            }
            rows.push({button,state,dpi,width:w,height:h});
          }
        }
        check(rows.length>0,'at least one new state contains live theme pixels');
        return rows;
      });
  }

  for(const api of ['GetIconThemeStruct','GetIconThemePointer','GetIconThemePointerForDPI']) {
    await probe(`windows-audit-icon-button-states-${api}`,[api],
      'Compares verified toolbar and transport button states against the native theme structure.',async sdk=>{
        const structure=api==='GetIconThemeStruct',scaled=api==='GetIconThemePointerForDPI';
        const scales=scaled?[256,384]:[256];
        const cases=[['toolbar_grid',0,11],['toolbar_grid',1,12],['toolbar_snap',1,14],
          ['toolbar_metro',1,23],['transport_play',0,26],['transport_play',1,27],['transport_repeat',1,31]];
        const rows=[];
        for(const dpi of scales) {
          const theme=structure?(await sdk(api,'buttons')).returnValue:null;
          for(const [button,state,index] of cases) {
            const expected=await reference(`probe-audit-icon-theme ${scaled?'scaled-index':'button-index'} ${index} ${dpi}`);
            if(expected==='absent') {
              const actual=structure?theme[button][state]:await sdk(api,{button,state},...(scaled?[dpi]:[]));
              same(actual,null,'SDK button state without pixels');
              continue;
            }
            const [w,h,digest]=expected.trim().split(/\s+/).map(Number);
            if(structure) {
              same([theme[button][state]?.width,theme[button][state]?.height],[w,h],'native button dimensions');
            } else {
              const result=await sdk(api,{button,state,mode:'bitmap'},...(scaled?[dpi]:[]));
              const {width,height,handle:token}=result.bitmap;
              const bitmap={handle:token};
              try {
                const pixels=await native('method',bitmap,'ReadPixels',0,0,width,height);
                same([width,height,bitmapDigest(pixels)],[w,h,digest],'native button pixels and dimensions');
              } finally { await reaper.native.release(bitmap); }
            }
            rows.push({button,state,dpi,w,h});
          }
        }
        check(rows.length>=2,'multiple live control states in the native theme');
        return rows;
      });
  }

  await probe('windows-audit-icon-named',['GetIconThemePointer'],
    'Matches actual toolbar-icon presence, dimensions and sampled pixels at the current scale.',async sdk=>{
      const results=[];
      for(const key of ['toolbar_save','toolbar_open','reaweb_missing_icon_225']) {
        const expected=await reference('probe-audit-icon-theme named '+key+' 256');
        results.push({key,bitmap:compareIcon(await sdk('GetIconThemePointer',key),expected)});
      }
      check(results.some(row=>row.bitmap?.pixels>0) && results.at(-1).bitmap===null,'live toolbar pixels and missing entry');
      return results;
    });

  await probe('windows-audit-icon-dpi',['GetIconThemePointerForDPI'],
    'Compares named previews and toolkit structure dimensions at two explicit SDK scales.',async sdk=>{
      const results=[];
      for(const dpi of [256,384]) {
        const expected=(await reference('probe-audit-icon-theme scaled all '+dpi)).split(' ').map(Number);
        const actual=await sdk('GetIconThemePointerForDPI',null,dpi);
        same(iconDimensions(actual),expected.slice(1),'DPI-specific toolbar dimensions');
        const named=await reference('probe-audit-icon-theme scaled toolbar_save '+dpi);
        const bitmap=compareIcon(await sdk('GetIconThemePointerForDPI','toolbar_save',dpi),named);
        check(bitmap?.pixels>0,'DPI-specific native pixels');
        results.push({dpi,bitmap});
      }
      return results;
    });

  await probe('windows-audit-icon-structure',['GetIconThemeStruct'],
    'Matches the real SDK structure size and published toolbar prefix to C++.',async sdk=>{
      const expected=(await reference('probe-audit-icon-theme structure all 256')).split(' ').map(Number);
      const actual=await sdk('GetIconThemeStruct',null);
      same([actual.out.szOut,...iconDimensions(actual.returnValue)],expected,'native icon size and toolbar prefix');
      check(expected[0]>0 && expected[1]>0,'host returned an icon theme and toolbar pixels');
      return {size:actual.out.szOut,fields:toolbar.length,save:actual.returnValue.toolbar_save};
    });

  for(const api of ['GetIconThemeStruct','GetIconThemePointer','GetIconThemePointerForDPI']) {
    await probe(`windows-audit-theme-transport-${api}`,[api],
      'Compares transport and track skin fields and low DPI scales with real C++ theme objects.',async sdk=>{
        const names=['transport_rew','transport_fwd','transport_stop','mixer_menubutton','track_io'];
        const scales=api==='GetIconThemePointerForDPI'?[0,16,256]:[256];
        const digest=key=>key.trim().split(/\s+/).map(Number);
        const results=[];
        for(const dpi of scales) {
          const structure=api==='GetIconThemeStruct'?(await sdk(api,null)).returnValue:null;
          for(const key of names) {
            const kind=api==='GetIconThemePointerForDPI'?'scaled':'named';
            const expected=await reference(`probe-audit-icon-theme ${kind} ${key} ${dpi}`);
            if(expected==='absent'||expected==='present') continue;
            const [width,height,...rest]=digest(expected);
            const actual=structure?structure[key]:(await sdk(api,key,...(kind==='scaled'?[dpi]:[]))).bitmap;
            same([actual?.width,actual?.height],[width,height],'live SDK theme entry dimensions');
            if(!structure) same([actual.preview.width,actual.preview.height,hashBytes(actual.preview.pixels)],rest,'native preview pixels');
            results.push({dpi,key,width,height});
          }
        }
        check(results.length>0,'host returned actual transport or track skin images');
        if(scales.length>1) check(scales.every(dpi=>results.some(row=>row.dpi===dpi)),'host supplied skin images at all scales');
        return results;
      });
  }

  for (const [api,kind,scales] of [
    ['GetIconThemePointer','named-full',[256]],['GetIconThemePointerForDPI','scaled-full',[32,1536]],
  ]) {
    await probe('windows-audit-icon-copy-'+kind,[api],
      'Copies a complete named toolbar bitmap and compares every native pixel at the requested scale.',async sdk=>{
        const copies=[];
        for(const dpi of scales) {
          const expected=(await reference(`probe-audit-icon-theme ${kind} toolbar_save ${dpi}`)).trim().split(/\s+/).map(Number);
          check(expected.length===5 && expected[0]>0 && expected[1]>0,'native toolbar bitmap is available');
          const request={name:'toolbar_save',mode:'bitmap'};
          const result=await sdk(api,request,...(kind==='scaled-full'?[dpi]:[]));
          const {handle,width,height}=result.bitmap;
          const bitmap={handle};
          try {
            const pixels=[];
            const rows=Math.max(1,Math.floor(8192/width));
            for(let y=0;y<height;y+=rows)
              pixels.push(...await native('method',bitmap,'ReadPixels',0,y,width,Math.min(rows,height-y)));
            same([width,height,width,height,bitmapDigest(pixels)],expected,'full native toolbar pixels');
            copies.push({dpi,width,height,digest:expected[4]});
          } finally { await reaper.native.release(bitmap); }
        }
        return copies;
      });
  }

  await probe('windows-audit-media-metadata-list',['GetMediaFileMetadata'],
    'Verifies metadata-key enumeration, literal tag values and unknown-key behavior on a real WAV source.',async sdk=>{
      const source=await native('PCM_Source_CreateFromFile',directory+'/source.wav');
      check(source,'native source for metadata');
      try {
        const values=[];
        for(const [mode,key] of ['', 'INFO:INAM','REAWEB:UNAVAILABLE'].entries()) {
          const result=await objectText('metadata',4096,mode,()=>sdk('GetMediaFileMetadata',source,key,null,4096),'bufOutNeedBig');
          values.push({key,text:result.text,status:result.status});
        }
        check(values[0].text.includes('INFO:INAM'),'metadata keys listed');
        same(values[1].text,'SDK WAV fixture','actual WAV title value');
        same(values[2].text,'','unknown metadata tag');
        return values;
      } finally { await reaper.native.release(source); }
    });

  await probe('windows-audit-evidence-binary-metadata',['GetMediaFileMetadata'],
    'Compares native ID3 binary frame handling and bounded output.',async sdk=>{
      const source=await native('PCM_Source_CreateFromFile',directory+'/sdk-audit-cover.wav');
      if(!source) blocked('The host could not open the WAV with embedded ID3 metadata.');
      try {
        const list=await objectText('metadatapic',4096,0,()=>sdk('GetMediaFileMetadata',source,'',null,4096),'bufOutNeedBig');
        const observed=[];
        for(const [i,tag] of ['APIC','GEOB','PRIV','MCDI','UFID'].entries()) {
          const key='ID3:'+tag;
          const value=await objectText('metadatapic',256,i+1,
            ()=>sdk('GetMediaFileMetadata',source,key,null,256),'bufOutNeedBig');
          observed.push({key,status:value.status,text:value.text});
          if(value.text==='[Binary data]') {
            const short=await objectText('metadatapic',8,i+1,
              ()=>sdk('GetMediaFileMetadata',source,key,null,8),'bufOutNeedBig');
            same(short.text,'[Binary','actual truncated placeholder');
            return {keys:list.text,matched:key,full:value.text,short:short.text};
          }
        }
        blocked('No native binary placeholder. '+JSON.stringify({keys:list.text,observed}));
      } finally { await reaper.native.release(source); }
    });

  const hostText=async (kind,key,capacity,result,field)=>{
    const direct=await reference(`probe-audit-host-text ${kind} ${key} ${capacity}`);
    if(direct==='overflow') blocked('The C++ SDK exceeded the declared output buffer capacity.');
    const expected=direct.split(' ').map(Number);
    const text=result.out?.[field] ?? '';
    const bytes=new TextEncoder().encode(text);
    same([+Boolean(result.returnValue),bytes.length,hashBytes(bytes)],expected,'C++ text output and status');
    return text;
  };

  await probe('windows-audit-time-position-modes',['format_timestr_pos'],
    'Checks every SDK time position display mode at a noninteger project position.',async sdk=>{
      const results=[];
      for(const mode of [-1,0,1,2,3,4,5]) {
        const row=await reference('probe-audit-text-format position 128 '+mode);
        const separator=row.indexOf(' ');
        check(separator>0,'C++ position formatting reference');
        const value=(await sdk('format_timestr_pos',61.375,null,128,mode)).out.buf;
        same(value,row.slice(separator+1),'position display mode '+mode);
        check(value.length,'formatted position');
        results.push({mode,text:value});
      }
      check(new Set(results.map(({text})=>text)).size>=4,'distinct SDK position modes');
      return results;
    });

  await probe('windows-audit-free-owned-chunks',['FreeHeapPtr'],
    'Releases allocations from both SDK chunk getters and rejects stale and wrong-class handles.',async sdk=>{
      const values=[];
      for(const [label,api,args] of [['first','GetSetObjectState',[]],['second','GetSetObjectState2',[false]]]) {
        const expected=(await reference('probe-audit-owned-chunk '+label)).split(' ').map(Number);
        const chunk=await native(api,track,{owned:true},...args);
        check(chunk?.allocation && chunk.text.startsWith('<TRACK'),'actual owned state chunk');
        const bytes=new TextEncoder().encode(chunk.text);
        try {
          same([bytes.length,hashBytes(bytes)],expected,'native heap chunk contents');
          await sdk('FreeHeapPtr',chunk.allocation);
          same(await sdk('FreeHeapPtr',chunk.allocation).then(()=>null,e=>e.code),'INVALID_HANDLE','double free rejected');
          values.push({api,chunkBytes:bytes.length,released:true});
        } finally { await reaper.native.release(chunk.allocation).catch(()=>{}); }
      }
      same(await sdk('FreeHeapPtr',track).then(()=>null,e=>e.code),'INVALID_HANDLE','cannot free a borrowed track');
      return values;
    });

  await probe('windows-audit-config-scalars',['get_config_var'],
    'Compares the documented CPU, FX-load and platform-specific typed configuration values with C++.',async sdk=>{
      const results=[];
      for(const key of ['__numcpu','__fx_loadstate_ctx','__linux_rt_prio']) {
        const [found,size,data]=(await reference('probe-audit-config-scalar '+key)).split(' ').map(Number);
        const actual=await sdk('get_config_var',key,null);
        same([actual.returnValue,actual.out.szOut],[found ? data : null,size],'C++ typed configuration '+key);
        results.push({key,size,value:actual.returnValue});
      }
      check(results[0].value>0,'actual CPU count');
      return results;
    });

  await probe('windows-audit-evidence-linux-priority',['get_config_var'],
    'Checks the Linux realtime priority representation against the native configuration export.',async sdk=>{
      const [found,size,value]=(await reference('probe-audit-linux-priority')).split(' ');
      if (found!=='1' || size!=='1') blocked('Host did not expose the one-byte priority field.');
      const result=await sdk('get_config_var','__linux_rt_prio',null);
      same([result.out.szOut,result.returnValue],[1,Number(value)],'same priority byte');
      return {size:1,value:result.returnValue};
    });

  await probe('windows-audit-config-text',['get_config_var_string'],
    'Checks a persisted scratch INI value with the full text, short output and deleted-key modes.',async (sdk,mode)=>{
      const key='sdk235_config_'+mode;
      const value='Native SDK 235 configuration';
      try {
        check(await native('set_config_var_string',key,value,3)>0,'write isolated profile value');
        const full=await hostText('ini',key,128,await sdk('get_config_var_string',key,null,128),'bufOut');
        same(full,value,'full INI text');
        const short=await hostText('ini',key,6,await sdk('get_config_var_string',key,null,6),'bufOut');
        check(short.length<full.length,'short INI buffer');
        await native('set_config_var_string',key,'=delete=',3);
        const missing=await sdk('get_config_var_string',key,null,128);
        await hostText('ini',key,128,missing,'bufOut');
        same(missing.returnValue,false,'deleted INI key');
        return {full,short,missing:true};
      } finally { await native('set_config_var_string',key,'=delete=',3); }
    });

  await probe('windows-audit-midi-config-empty',['get_midi_config_var'],
    'Compares deprecated MIDI configuration return pointer presence and zero output size with C++.',async sdk=>{
      const verified=[];
      for(const key of ['midi','midiins','midiouts','sdk_config_missing']) {
        const [hasData,size]=(await reference('probe-audit-midi-config '+key)).split(' ').map(Number);
        if(hasData || size!==0) blocked('The C++ host returned an untyped MIDI configuration layout for '+key+'.');
        const result=await sdk('get_midi_config_var',key,null);
        same([result.returnValue,result.out.szOut],[null,0],'deprecated SDK result');
        verified.push(key);
      }
      return {verified,empty:true};
    });

  await probe('windows-audit-shortcut-text-bounds',['GetActionShortcutDesc'],
    'Compares a real keyboard assignment with a truncated buffer and out-of-range shortcut index.',async sdk=>{
      const section=await native('SectionFromUniqueID',0);
      const values=[];
      for(const [index,capacity] of [[0,4],[999,128]]) {
        const result=await sdk('GetActionShortcutDesc',section,40029,index,null,capacity);
        const text=await hostText('shortcut',index,capacity,result,'descOut');
        same(result.returnValue,index===0,'expect an assigned shortcut only at index zero');
        values.push({index,capacity,text,found:result.returnValue});
      }
      check(values[0].text.length,'short assignment description');
      return values;
    });

  await probe('windows-audit-armed-section-buffer',['GetArmedCommand'],
    'Checks full section writeback into an explicitly owned text buffer for a MIDI editor command.',async sdk=>{
      const prior=await native('GetArmedCommand',null,128);
      const capacity=128;
      const buffer=await native('realloc_cmd_register_buf',[],capacity);
      try {
        await native('ArmCommand',1017,'MIDI Editor');
        const expected=JSON.parse(await reference('probe-armed-id-only all'));
        const result=await sdk('GetArmedCommand',buffer,capacity);
        same([result.returnValue,result.out.secOut],[expected[0],expected[2]],'C++ command plus section');
        const bytes=Array.from(new TextEncoder().encode(expected[2]+'\0'));
        same(await native('method',buffer,'ReadBytes',0,bytes.length),bytes,'section bytes and terminator');
        return {command:result.returnValue,section:result.out.secOut,managed:true};
      } finally {
        await native('ArmCommand',prior.returnValue,prior.out.secOut||'');
        await native('realloc_cmd_clear',buffer);
      }
    });

  await probe('windows-audit-accessor-stereo',['GetAudioAccessorSamples'],
    'Checks stereo interleaving and offset with native inline and document-buffer sample output.',async sdk=>{
      const audio=await audioTake(target,false,'sdk-audit-stereo.wav',.5);
      const accessor=await native('CreateTakeAudioAccessor',audio.take);
      const buffer=await native('realloc_cmd_register_buf',[],16*8);
      try {
        const [status,time,...samples]=(await reference('probe-audit-accessor-stereo all')).split(' ').map(Number);
        check(status===1 && samples.length===16 && samples[0]>.2 && samples[1]<-.4,'actual stereo C++ samples');
        const args=[accessor,48000,2,time,8];
        const inline=await sdk('GetAudioAccessorSamples',...args,null);
        same([inline.returnValue,inline.out.samplebuffer],[status,samples],'inline stereo parity');
        const owned=await sdk('GetAudioAccessorSamples',...args,buffer);
        same([owned.returnValue,owned.out.samplebuffer],[status,buffer],'managed output handle');
        same(await native('method',buffer,'ReadDoubles',0,16),samples,'managed interleaved PCM');
        return {time,channels:2,frames:8,firstPair:samples.slice(0,2),managed:true};
      } finally {
        await native('realloc_cmd_clear',buffer);
        if(accessor) await native('DestroyAudioAccessor',accessor);
        await native('DeleteTrackMediaItem',target,audio.item);
      }
    });

  await probe('windows-audit-audio-buffer-wide',['GetAudioAccessorSamples','GetMediaItemTake_Peaks'],
    'Checks audio sample and take peak buffers above 1 MiB against native C++.',async sdk=>{
      const audio=await audioTake(target,true,'sdk-audit-stereo.wav',.5);
      const accessor=await native('CreateTakeAudioAccessor',audio.take);
      const frames=70000, buffer=await native('realloc_cmd_register_buf',[],frames*16);
      const read=(slot,count)=>native('method',buffer,'ReadDoubles',slot*8,count);
      try {
        const [status,time,...expected]=(await reference('probe-audit-accessor-stereo wide')).split(' ').map(Number);
        check(status===1 && expected[0]>.2 && expected[1]<-.4,'actual native PCM samples');
        const actual=await sdk('GetAudioAccessorSamples',accessor,48000,2,time,frames,buffer);
        same([actual.returnValue,actual.out.samplebuffer],[status,buffer],'capacity accepted by accessor');
        same([...(await read(0,16)),...(await read(910,2)),...(await read(frames*2-2,2))],expected,'interleaved sample slices');
        const [peakStatus,...peaks]=(await reference('probe-audit-take-peaks-wide compare')).split(' ').map(Number);
        check(peakStatus>0 && peaks.some(x=>x!==0),'native take produced peaks');
        const result=await sdk('GetMediaItemTake_Peaks',audio.take,48000,1.125,1,frames,0,buffer);
        same(result.returnValue,peakStatus,'native take peak result');
        const populated=peakStatus&0xfffff;
        check(populated>0,'native take peak count');
        same([...(await read(0,2)),...(await read(frames,2))],peaks,'take peak slots match C++');
        return {frames,capacity:frames*16,samples:expected.slice(0,2),populated};
      } finally {
        await native('realloc_cmd_clear',buffer);
        await native('DestroyAudioAccessor',accessor);
        await native('DeleteTrackMediaItem',target,audio.item);
      }
    });

  await probe('windows-audit-source-peaks-wide',['PCM_Source_GetPeaks'],
    'Compares the SDK source peak count, maximum and minimum blocks in a buffer above 1 MiB.',async sdk=>{
      const audio=await audioTake(target,true,'sdk-audit-stereo.wav',.5);
      const source=await native('GetMediaItemTake_Source',audio.take);
      const frames=70000, buffer=await native('realloc_cmd_register_buf',[],frames*16);
      const read=(slot,count)=>native('method',buffer,'ReadDoubles',slot*8,count);
      try {
        const [status,...peaks]=(await reference('probe-audit-take-peaks-wide source')).split(' ').map(Number);
        check(status>0 && peaks.some(x=>x!==0),'SDK produced actual source peaks');
        const result=await sdk('PCM_Source_GetPeaks',source,48000,.125,1,frames,0,buffer);
        same([result.returnValue,result.out.buf],[status,buffer],'native result and managed handle');
        same([...(await read(0,2)),...(await read(frames,2))],peaks,'native peak block layout');
        return {frames,bytes:frames*16,populated:status&0xfffff,peaks};
      } finally {
        await native('realloc_cmd_clear',buffer);
        await native('DeleteTrackMediaItem',target,audio.item);
      }
    });

  await probe('windows-audit-device-info-wasapi',['GetAudioDeviceInfo'],
    'Compares all documented audio device attributes on a real shared Windows audio driver.',async sdk=>{
      const values={};
      for(const key of ['MODE','IDENT_IN','IDENT_OUT','BSIZE','SRATE','BPS']) {
        const result=await sdk('GetAudioDeviceInfo',key,null,512);
        const text=await hostText('device',key,512,result,'descOut');
        values[key]=result.returnValue ? text : null;
      }
      if(!values.MODE?.toLowerCase().includes('wasapi')) blocked('No active shared WASAPI device in the isolated profile.');
      check(Number(values.BSIZE)>0 && Number(values.SRATE)>0,'positive real device configuration');
      return values;
    });

  await probe('windows-audit-evidence-device-closed',['GetAudioDeviceInfo'],
    'Compares a recognized audio attribute with the isolated device closed.',async sdk=>{
      const wasRunning=await native('Audio_IsRunning');
      try {
        if(wasRunning) await native('Audio_Quit');
        if(await native('Audio_IsRunning')) blocked('The isolated host immediately reopened its audio device.');
        const result=await sdk('GetAudioDeviceInfo','BSIZE',null,256);
        const text=await hostText('device','BSIZE',256,result,'descOut');
        check(!result.returnValue && !text,'closed audio device supplies no buffer size');
        return {running:false,attribute:'BSIZE',status:result.returnValue};
      } finally { if(wasRunning) await native('Audio_Init'); }
    });

  await probe('windows-audit-color-indexes',['GetColorTheme'],
    'Compares SDK color indices with C++.',async sdk=>{
      const colors=[];
      for(const index of [80,81,103,104]) {
        const fallback=-713;
        const expected=Number(await reference(`probe-audit-color-index ${index} ${fallback}`));
        check(Number.isInteger(expected),'C++ color value');
        const value=await sdk('GetColorTheme',index,fallback);
        same(value,expected,'SDK color '+index);
        colors.push({index,value});
      }
      check(colors.some(({value})=>value!==-713),'real theme colors');
      return colors;
    });

  await probe('windows-audit-color-fonts',['GetColorTheme'],
    'Compares Windows LOGFONT fields and fallback values with C++.',async sdk=>{
      const fonts=[];
      for(const index of [-1,-2]) {
        const expected=(await reference(`probe-audit-font-index ${index} -713`)).split(' ').map(Number);
        const value=await sdk('GetColorTheme',index,-713);
        if(expected.length===1 && expected[0]===-713) same(value,-713,'host font fallback');
        else {
          const fields=['height','width','escapement','orientation','weight','italic','underline','strikeOut','charSet',
            'outPrecision','clipPrecision','quality','pitchAndFamily'];
          check(expected.length>=fields.length,'native LOGFONT fields available');
          same(fields.map(field=>value[field]),expected.slice(0,fields.length),'copied LOGFONT numeric fields');
          const face=expected.slice(fields.length);
          check(face.length>1 && face.every(byte=>byte>=32 && byte<=126),'stock theme font provides an ASCII face name');
          same(value.face,String.fromCharCode(...face),'copied LOGFONT face');
          check(value.height!==0 && value.weight>0,'nonempty stock theme font');
        }
        fonts.push({index,value});
      }
      check(fonts.some(({value})=>typeof value==='object'),'host returned a real LOGFONT');
      return {fonts};
    });

  await probe('windows-audit-dock-quiet-cycle',['DockWindowAdd','DockWindowAddEx','DockWindowRemove'],
    'Docks a standalone window with allowShow=false and verifies native parent placement and removal.',async (sdk,mode)=>{
      const docked=()=>reaper.window.isDocked();
      const dock=()=>reference('probe-docker-document-slot quiet').then(Number);
      const key='sdk_quiet_dock_'+mode;
      const prior=await native('GetConfigWantsDock',key);
      const open=async (name,value,slot)=>{
        await sdk(name,'self','SDK dock without forced show',value,false);
        await until(docked,Boolean,'quiet dock registration');
        same(await dock(),slot,'native Docker index');
        await sdk('DockWindowRemove','self');
        await until(docked,value=>!value,'quiet dock removal');
        same(await dock(),-1,'native window no longer docked');
      };
      try {
        await open('DockWindowAdd',0,0);
        await native('Dock_UpdateDockID',key,1);
        await open('DockWindowAddEx',key,1);
        return {allowShow:false,legacySlot:0,namedSlot:1,removed:true};
      } finally {
        if(await docked()) await native('DockWindowRemove','self');
        await native('Dock_UpdateDockID',key,prior);
      }
    });

  await probe('windows-audit-dock-refresh-stale',['DockWindowRefreshForHWND'],
    'Rejects a closed SDK-owned FX window token before attempting a targeted repaint.',async (sdk,mode,record)=>{
      const get=()=>native('TrackFX_GetFloatingWindow',track,0);
      await native('TrackFX_Show',track,0,3);
      try {
        const window=await until(get,Boolean,'floating FX probe');
        same(await reference('probe-dock-fx-window live'),'open','C++ saw the native FX window');
        await native('TrackFX_Show',track,0,2);
        await until(get,value=>!value,'FX window closed');
        same(await reference('probe-dock-fx-window closed'),'closed','C++ confirmed the window closed');
        const error=await sdk('DockWindowRefreshForHWND',window).then(()=>null,e=>e.code);
        same(error,'INVALID_HANDLE','stale refresh target rejected');
        record('DockWindowRefreshForHWND',[window],{error});
        return {closedHandleRejected:true};
      } finally { await native('TrackFX_Show',track,0,2); }
    });

  await probe('windows-audit-menu-duplicate',['DuplicateCustomizableMenu'],
    'Copies an actual nested menu into a new and an existing owned popup, then queries the copied action.',async (sdk,mode)=>{
      let first,second;
      const section=await native('SectionFromUniqueID',0);
      const queries=async()=> (await reaper.fs.readText('surface.txt')).split(/\r?\n/).filter(line=>line.startsWith('togglequery ')).length;
      try {
        const before=await queries();
        const referenceResult=await reference('probe-audit-menu-duplicate attach');
        same(referenceResult,'nested copy','C++ duplicated a distinct child menu');
        const referenceQueried=await queries()>before;
        const menu=await native('GetContextMenu',0);
        const other=await native('GetContextMenu',1);
        check(menu && other,'native source menus');
        const created=await sdk('DuplicateCustomizableMenu',menu,null);
        first=created.out.destmenu;
        check(created.returnValue && first,'allocated destination');
        const seed=await sdk('DuplicateCustomizableMenu',other,null);
        second=seed.out.destmenu;
        check(seed.returnValue && second,'second destination');
        const reused=await sdk('DuplicateCustomizableMenu',menu,second);
        same([reused.returnValue,reused.out.destmenu],[true,second],'existing destination retained');
        same(await reference('probe-audit-menu-duplicate detach'),'detached','original nested menu removed');
        const observed=[];
        for (const destination of [first,second]) {
          const offset=await queries();
          await native('kbd_ProcessActionsMenu',destination,section);
          observed.push(await queries()>offset);
        }
        await reaper.native.release(first);
        same(await sdk('DuplicateCustomizableMenu',menu,first).then(()=>null,e=>e.code),
          'INVALID_HANDLE','released destination rejected');
        first=null;
        if (!referenceQueried && observed.every(value=>!value))
          blocked('The SDK copied a distinct nested menu and bridge create/reuse completed, but kbd_ProcessActionsMenu queried neither copied child action.');
        same(observed,[true,true],'copied actions remain after source mutation');
        return {nestedActionCopied:true,reused:true,staleDestinationRejected:true};
      } finally {
        await reference('probe-audit-menu-duplicate detach').catch(()=>{});
        if(first) await reaper.native.release(first).catch(()=>{});
        if(second) await reaper.native.release(second).catch(()=>{});
      }
    });

  await probe('windows-audit-enum-projects-modes',['EnumProjects'],
    'Queries a real saved project by index, without a filename, and with full and truncated path buffers.',async (sdk,mode)=>{
      const file='SDK245-'+mode+'.rpp';
      await native('Main_SaveProjectEx',0,directory+'/'+file,8);
      const passed=[];
      let current;
      for (const [index,capacity] of [[-1,512],[0,0],[0,16],[1024,0]]) {
        const expected=(await reference('probe-audit-project-name '+index+' '+capacity)).split(' ').map(Number);
        const result=await sdk('EnumProjects',index,null,capacity);
        const path=result?.out?.projfnOutOptional ?? '';
        const project=result?.returnValue ?? (result?.handle ? result : null);
        const data=new TextEncoder().encode(path);
        same([+Boolean(project),data.length,hashBytes(data)],expected,'SDK project result and path');
        if (index===-1) {
          check(path.endsWith(file),'saved project filename');
          current=project;
        }
        if(index===0) same(project,current,'current and numbered lookup refer to one project');
        passed.push({index,capacity,found:Boolean(expected[0]),bytes:data.length});
      }
      return passed;
    });

  await probe('windows-audit-project-extstate-large',['EnumProjExtState'],
    'Compares enumeration of a 90,000-byte project value through an owned output buffer with C++.',async (sdk,mode)=>{
      const section='SDK245_'+mode;
      const text='SDK245ABCD'.repeat(9000);
      const capacity=100000;
      const buffer=await native('realloc_cmd_register_buf',[],capacity);
      try {
        await native('SetProjExtState',0,section,'PAYLOAD',text);
        const [found,length,digest,key]=(await reference('probe-audit-project-extstate '+section+' 0')).split(' ');
        same([+found,+length,key],[1,text.length,'PAYLOAD'],'C++ project state record');
        const result=await sdk('EnumProjExtState',0,section,0,null,128,buffer,capacity);
        const value=new TextEncoder().encode(result.out.valOutOptional);
        same([result.returnValue,result.out.keyOutOptional,value.length,hashBytes(value)],[true,key,+length,+digest],
          'complete SDK output');
        for (const [offset,size] of [[0,12],[text.length-4,5]]) {
          const bytes=await native('method',buffer,'ReadBytes',offset,size);
          same(bytes,Array.from(new TextEncoder().encode((text+'\0').slice(offset,offset+size))),'actual managed bytes and terminator');
        }
        const end=await sdk('EnumProjExtState',0,section,1,null,0,null,0);
        same(end.returnValue ?? end,false,'end of SDK enumeration');
        return {length:value.length,digest:+digest,key,managedCapacity:capacity,ended:true};
      } finally {
        await native('SetProjExtState',0,section,'PAYLOAD','');
        await native('realloc_cmd_clear',buffer);
      }
    });

  for(const [label,api,output] of [['envelope','Envelope_FormatValue','bufOut'],['time','format_timestr','buf']])
    await probe('windows-audit-text-format-'+label,[api],
      'Compares actual bounded text output and managed buffer bytes with the native SDK.',async sdk=>{
        const prefix=label==='envelope' ? [await native('GetFXEnvelope',track,0,0,true),.375] : [3661.375];
        check(prefix[0]!==null,'formatting fixture');
        const values=[];
        for (const capacity of [128,5]) {
          const expected=await reference('probe-audit-text-format '+label+' '+capacity);
          if(expected==='overflow') blocked('The C++ SDK exceeded the declared short buffer capacity.');
          const split=expected.indexOf(' ');
          const text=split<0 ? '' : expected.slice(split+1);
          same(new TextEncoder().encode(text).length,Number(expected.slice(0,split<0?undefined:split)),'C++ UTF-8 byte length');
          const buffer=await native('realloc_cmd_register_buf',[],capacity);
          try {
            const actual=await sdk(api,...prefix,buffer,capacity);
            same(actual.out[output],text,'SDK formatted result');
            const bytes=Array.from(new TextEncoder().encode(text+'\0'));
            same(await native('method',buffer,'ReadBytes',0,bytes.length),bytes,'SDK text writeback');
            values.push({capacity,text});
          } finally { await native('realloc_cmd_clear',buffer); }
        }
        check(values[0].text.length>0,'C++ positive text result');
        return values;
      });

  await probe('windows-audit-text-format-length',['format_timestr_len'],
    'Compares all SDK length display modes at a nonzero time offset with native C++.',async sdk=>{
      const values=[];
      for (const mode of [-1,0,1,2,3,4,5]) {
        const referenceText=await reference('probe-audit-text-format length 128 '+mode);
        const split=referenceText.indexOf(' ');
        check(split>0,'C++ length formatter output');
        const text=referenceText.slice(split+1);
        check(text.length>0,'native formatted length');
        const result=await sdk('format_timestr_len',3.25,null,128,2.125,mode);
        same(result.out.buf,text,'SDK length format mode '+mode);
        values.push({mode,text});
      }
      check(new Set(values.map(({text})=>text)).size>=4,'distinct SDK length output modes');
      return {offset:2.125,values};
    });

  for (const [api,event,args,expected] of [
    ['CSurf_SetAutoMode','automation',[3],3],
    ['CSurf_SetPlayState','playstate',[true,true,false],3],
    ['CSurf_SetRepeatState','repeat',[true],1],
    ['CSurf_SetSurfaceMute','mute',[track,true],1],
    ['CSurf_SetSurfacePan','pan',[track,.4375],.4375],
    ['CSurf_SetSurfaceRecArm','arm',[track,true],1],
    ['CSurf_SetSurfaceSelected','selected',[track,true],1],
    ['CSurf_SetSurfaceSolo','solo',[track,true],1],
    ['CSurf_SetSurfaceVolume','volume',[track,.3125],.3125],
  ]) await probe('windows-audit-surface-exclude-'+event,[api],
    'Compares exclusion of a live registered control surface against C++ and verifies that peers still receive the event.',
    async (sdk,mode,record)=>{
      const first=await native('plugin_register','csurf_inst','stats');
      check(first,'first registered bridge control surface');
      let second, published=false;
      const read=async id=>(await reaper.native.read(id))[event];
      const log=async()=> (await reaper.fs.readText('surface.txt')).split(/\r?\n/).filter(line=>{
        const [kind,value]=line.split(' ');
        return kind===event && Number(value)===expected;
      }).length;
      try {
        second=await native('plugin_register','csurf_inst','stats');
        check(second,'second registered bridge control surface');
        const sample=async()=>[await read(first),await read(second),await log()];
        const compare=(before,after,delta)=>{
          same([after[0].count-before[0].count,after[1].count-before[1].count,after[2]-before[2]],delta,
            'notification deltas across both surfaces and the C++ observer');
          for (let i=0;i<2;++i) if (delta[i]) same(after[i].value,expected,'notification value');
        };
        let before=await sample();
        same(await reference('probe-surface-exclusion '+event),'called','C++ exclusion reference');
        let after=await sample();
        compare(before,after,[1,1,0]);
        before=after;
        same(await reference('probe-surface-publication add'),'1','native owner published its surface');
        published=true;
        const external={nativeSurface:'sdk-audit-native-surface'};
        await sdk(api,...args,external);
        after=await sample();
        compare(before,after,[1,1,0]);
        same(await reference('probe-surface-publication remove'),'1','native owner revoked publication');
        published=false;
        same(await sdk(api,...args,external).then(()=>null,e=>e.code),'INVALID_HANDLE','revoked surface');
        same(await sample(),after,'revoked surface caused no broadcast');
        before=after;
        await sdk(api,...args,first);
        after=await sample();
        compare(before,after,[0,1,1]);
        before=after;
        await sdk(api,...args,second);
        after=await sample();
        compare(before,after,[1,0,1]);
        if (event==='automation') {
          const buffer=await native('realloc_cmd_register_buf',[],8);
          try {
            same(await sdk(api,...args,buffer).then(()=>null,e=>e.code),'INVALID_HANDLE','wrong registration type');
            same(await sample(),after,'wrong registration caused no broadcast');
          } finally { await native('realloc_cmd_clear',buffer); }
        }
        const removed=await native('plugin_register','-csurf_inst',first);
        check(Number.isInteger(removed),'SDK removal status');
        const error=await sdk(api,...args,first).then(()=>null,e=>e.code);
        same(error,'INVALID_HANDLE','removed surface cannot be excluded');
        record(api,[...args,first],{error});
        const survivor=await read(second);
        const logAfterRemoval=await log();
        await sdk(api,...args,second);
        same(await read(second),survivor,'remaining surface can still be excluded');
        same(await log(),logAfterRemoval+1,'host still broadcasts after unregister');
        await reaper.native.release(second);
        same(await reaper.native.read(second).then(()=>null,e=>e.code),'INVALID_HANDLE','release invalidates the remaining registration');
        second=null;
        await native(api,...args,null);
        same(await log(),logAfterRemoval+2,'host still broadcasts after document release');
        return {event,value:expected,nativeExclusion:[1,1,0],publishedExclusion:[1,1,0],revoked:true,
          managedExclusions:[[0,1,1],[1,0,1]],removed};
      } finally {
        if(published) await reference('probe-surface-publication remove').catch(()=>{});
        if(second) await reaper.native.release(second).catch(()=>{});
        await reaper.native.release(first).catch(()=>{});
      }
    });

  await probe('windows-audit-literal-docker',['Dock_UpdateDockID','GetConfigWantsDock'],
    'Round-trips a literal host Docker identifier in C++ and the bridge.',async (sdk,mode)=>{
      const id='sdk-audit-shared-docker-'+mode, dock={id,scope:'host'};
      const read=async()=>Number(await reference('probe-audit-dock-read '+id));
      const write=async slot=>Number(await reference('probe-host-docker-set '+id+' '+slot));
      const prior=await read();
      try {
        same(await write(4),4,'C++ stored exact identifier');
        same(await sdk('GetConfigWantsDock',dock),4,'bridge read exact C++ identifier');
        await sdk('Dock_UpdateDockID',dock,5);
        same(await read(),5,'C++ read bridge update by the same identifier');
        same(await sdk('GetConfigWantsDock',dock),5,'bridge read its own update');
        return {cppToBridge:4,bridgeToCpp:5};
      } finally { await write(prior); }
    });

  await probe('windows-audit-published-dock-add',['DockWindowAdd','DockWindowAddEx'],
    'Compares the native parent and Docker assignment for an extension-owned window.',async sdk=>{
      const id='sdk-audit-native-window', title='SDK published dock window';
      const handle={nativeWindow:id}, dock={id,scope:'host'};
      const ref=op=>reference('probe-published-dock '+op);
      const state=async op=>(await ref(op)).split(' ').map(Number);
      const prior=Number(await reference('probe-audit-dock-read '+id));
      const write=slot=>reference('probe-host-docker-set '+id+' '+slot);
      const reset=async()=>{ await ref('remove'); await ref('reset'); };
      same(await ref('create'),'published','extension owns a live native window');
      try {
        const simple=await state('add');
        check(simple[0]>=0 && simple[3]===0,'C++ linked the window to a Docker');
        await reset();
        await sdk('DockWindowAdd',handle,title,2,true);
        same(await state('inspect'),simple,'simple docking matches native position and parent');
        await reset();
        same(Number(await write(4)),4,'set literal preference');
        const named=await state('add-ex');
        same(named[0],4,'named C++ dock occupied slot 4');
        await reset();
        await sdk('DockWindowAddEx',handle,title,dock,true);
        same(await state('inspect'),named,'named docking matches native position and parent');
        return {simple,named};
      } finally {
        await ref('destroy');
        await write(prior);
      }
    });

  await probe('windows-audit-published-dock',
    ['DockWindowAdd','DockWindowAddEx','DockWindowRemove','Dock_UpdateDockID','GetConfigWantsDock'],
    'Compares docking an extension-owned window and using a literal host Docker preference with C++.',async sdk=>{
      const id='sdk-audit-native-window', title='SDK published dock window';
      const window={nativeWindow:id}, dock={id,scope:'host'};
      const ref=op=>reference('probe-published-dock '+op);
      const state=async op=>(await ref(op)).split(' ').map(Number);
      const read=async()=>Number(await reference('probe-audit-dock-read '+id));
      const attachAnchor=async()=>{
        await ref('anchor');
        const a=await state('activate-anchor');
        const w=await state('activate-window');
        same([a[1],a[4],w[1],w[4]],[0,1,1,0],'host switches between its dock tabs');
      };
      const checkRemoved=async()=>{
        const a=await state('activate-anchor');
        const w=await state('activate-window');
        same([a[4],w[4]],[1,1],'the removed tab cannot take selection from the remaining tab');
        return [a,w];
      };
      const original=await read();
      same(await ref('create'),'published','native window publication');
      try {
        const cppAdd=await state('add');
        check(cppAdd[0]>=0 && cppAdd[3]===0,'C++ window docked');
        await attachAnchor();
        await ref('remove');
        const cppRemove=await checkRemoved();
        await ref('reset');
        await sdk('DockWindowAdd',window,title,2,true);
        same(await state('inspect'),cppAdd,'bridge window docked in same state as C++');
        await attachAnchor();
        await sdk('DockWindowRemove',window);
        same(await checkRemoved(),cppRemove,'bridge removal has the same native state as C++');
        await ref('reset');
        same(Number(await reference('probe-host-docker-set '+id+' 4')),4,'C++ stored literal Docker key');
        same(await sdk('GetConfigWantsDock',dock),4,'bridge read C++ preference');
        const cppEx=await state('add-ex');
        same(cppEx[0],4,'C++ AddEx observed the stored slot');
        await ref('remove');
        await ref('reset');
        await sdk('Dock_UpdateDockID',dock,5);
        same(await read(),5,'C++ read bridge preference');
        same(await sdk('GetConfigWantsDock',dock),5,'bridge read updated preference');
        await sdk('DockWindowAddEx',window,title,dock,true);
        const bridgeEx=await state('inspect');
        same(bridgeEx[0],5,'bridge AddEx observed the updated slot');
        await sdk('DockWindowRemove',window);
        same(await ref('destroy'),'destroyed','window retired');
        same(await sdk('DockWindowRemove',window).then(()=>null,e=>e.code),'INVALID_HANDLE','retired native window');
        return {requested:2,cppAdd,bridgeAdd:cppAdd,cppRemove,cppEx,bridgeEx,revoked:true};
      } finally {
        await ref('destroy');
        await reference('probe-host-docker-set '+id+' '+original);
      }
    });

  await probe('windows-audit-explorer-window',['OpenMediaExplorer'],
    'Compares the borrowed Media Explorer window with C++ and plays a selected file.',async (sdk,mode)=>{
      const expected=await reference('probe-audit-explorer-window inspect');
      check(/^-?\d+$/.test(expected),'C++ live Media Explorer window');
      const input={file:directory+'/source.wav',returnWindow:true};
      const window=await sdk('OpenMediaExplorer',input,true);
      check(typeof window?.handle==='string','borrowed HWND token');
      try {
        const dock=await native('DockIsChildOfDock',window,null);
        same(dock.returnValue,Number(expected),'borrowed window has the SDK docking state');
        same(await sdk('OpenMediaExplorer',{...input},true),window,'same window returns the same live token');
        await until(()=>native('MediaExplorerGetLastPlayedFileInfo',null,1024,null,null,null,null,null,null,null,null,512),
          r=>r.returnValue && (r.out.filenameOut||'').endsWith('source.wav'),'selected WAV reached native preview');
        same(await sdk('OpenMediaExplorer',input.file,false),true,'string input retains the success return');
      } finally { await reaper.native.release(window); }
      same(await native('DockIsChildOfDock',window,null).then(()=>null,e=>e.code),'INVALID_HANDLE','released token');
      return {borrowedHandle:true,cppDock:Number(expected),played:'source.wav',released:true};
    });

  await probe('windows-audit-host-menu-id',['AddCustomizableMenu'],
    'Compares literal host menu identifiers and registration past the app-scoped quota with C++.',async (sdk,mode)=>{
      const expected=Number(await reference('probe-host-menu-many '+mode));
      same(expected,66,'C++ registered more than 64 named menus');
      let count=0;
      for(let i=0;i<66;++i) {
        const id='sdk-audit-bridge-many-'+mode+'-'+i;
        if(await sdk('AddCustomizableMenu',{id,scope:'host'},null,null,false)) ++count;
      }
      same(count,expected,'bridge registered the same number of literal names');
      const id='sdk-audit-bridge-many-'+mode+'-65';
      same(await sdk('AddCustomizableMenu',{id,scope:'host'},null,null,false),false,'literal ID rejects a bridge duplicate');
      same(await reference('probe-host-menu-duplicate '+id),'0','C++ sees the exact registered bridge ID');
      return {cpp:expected,bridge:count,cppRejectedExactDuplicate:true};
    });

  await probe('windows-audit-docker-preference-open',['Dock_UpdateDockID'],
    'Observes which Docker receives a window when it is opened with the saved identifier.',async (sdk,mode)=>{
      const key='sdk_named_docker_'+mode;
      const before=await native('GetConfigWantsDock',key);
      const docked=()=>reaper.window.isDocked();
      const slots=[];
      try {
        for (const slot of [0,1]) {
          const expected=Number(await reference('probe-docker-preference-open '+slot));
          if (expected!==slot) blocked('The native SDK did not reopen the named fixture in Docker '+slot+': '+expected);
          await sdk('Dock_UpdateDockID',key,slot);
          await native('DockWindowAddEx','self','SDK named Docker preference',key,true);
          await until(docked,Boolean,'named fixture docked');
          const actual=Number(await reference('probe-docker-document-slot actual'));
          same(actual,expected,'window opened in the same Docker as C++');
          slots.push(actual);
          await native('DockWindowRemove','self');
          same(await until(docked,value=>!value,'fixture undocked'),false,'fixture removed');
        }
        return {slots,preferenceApplied:true};
      } finally {
        if(await docked()) await native('DockWindowRemove','self');
        await native('Dock_UpdateDockID',key,before);
      }
    });

  await probe('windows-audit-dock-activate-stale',['DockWindowActivate'],
    'Requires a fresh window token after a native floating FX window closes and opens again.',async(sdk,mode,record)=>{
      const get=()=>native('TrackFX_GetFloatingWindow',track,0);
      const show=value=>native('TrackFX_Show',track,0,value);
      await show(3);
      try {
        const window=await until(get,Boolean,'first floating FX window');
        same(await reference('probe-dock-fx-window before'),'open','native HWND is live');
        await show(2);
        await until(get,value=>!value,'FX window closed');
        same(await reference('probe-dock-fx-window closed'),'closed','native HWND closed');
        const stale=await sdk('DockWindowActivate',window).then(()=>null,e=>e.code);
        same(stale,'INVALID_HANDLE','stale window excluded before native activation');
        record('DockWindowActivate',[window],{error:stale});
        await show(3);
        const current=await until(get,Boolean,'floating FX window reopened');
        same(await reference('probe-dock-fx-window after'),'open','native HWND reopened');
        check(current.handle!==window.handle,'reopened FX window provides a refreshed token');
        return {closedHandleRejected:true,reopenedWithFreshHandle:true};
      } finally { await show(2); }
    });

  for (const [label,api] of [['create','CreateLocalOscHandler'],['destroy','DestroyLocalOscHandler']])
    await probe('windows-audit-osc-lifetime-'+label,[api],
      'Checks the effect of a local OSC handler and its lifecycle against native C++.',async sdk=>{
        const read=()=>native('GetMediaTrackInfo_Value',track,'B_MUTE');
        const write=async value=>{
          await native('SetMediaTrackInfo_Value',track,'B_MUTE',value);
          await native('CSurf_SetSurfaceMute',track,Boolean(value),null);
        };
        const packet=[47,116,114,97,99,107,47,49,47,109,117,116,101,0,0,0,44,102,0,0,63,128,0,0];
        const send=handler=>native('SendLocalOscMessage',handler,packet,packet.length);
        const nativeState=async action=>(await reference('probe-osc-lifetime '+action)).split(' ').map(Number);
        const original=await read();
        const create=label==='create' ? sdk : native;
        let handler;
        try {
          same((await nativeState('open'))[0],1,'native C++ OSC handler');
          await write(0);
          await nativeState('send');
          await until(read,value=>value===1,'C++ handler applies OSC track mute');
          const beforeClose=await nativeState('close');
          same(beforeClose[0],0,'C++ handler closed');
          await write(0);
          handler=await create('CreateLocalOscHandler',null,'queue');
          check(handler,'bridge local OSC handler');
          await send(handler);
          await until(read,value=>value===1,'bridge handler applies OSC track mute');
          const queued=await reaper.native.read(handler);
          check(Array.isArray(queued.packets),'managed incoming queue');
          const hasMute=queued.packets.some(p=>packet.slice(0,14).every((byte,i)=>p[i]===byte));
          if (label==='create') {
            if (beforeClose[1]>0) check(hasMute,'native and bridge both received mute feedback');
            return {mute:1,nativeFeedbackPackets:beforeClose[1],bridgeMuteFeedback:hasMute};
          }
          const keep=await native('CreateLocalOscHandler',null,'queue');
          check(keep,'independent handler');
          try {
            await sdk('DestroyLocalOscHandler',handler);
            await write(0);
            same(await reaper.native.read(handler).then(()=>null,e=>e.code),'INVALID_HANDLE','released queue');
            same(await send(handler).then(()=>null,e=>e.code),'INVALID_HANDLE','released handle cannot dispatch');
            same(await read(),0,'released registration leaves track unchanged');
            await send(keep);
            await until(read,value=>value===1,'independent handler still dispatches');
            same(await nativeState('status'),beforeClose,'native state unchanged after removal');
            return {released:true,staleBlocked:true,independentHandler:true,nativeFeedbackPackets:beforeClose[1]};
          } finally { await native('DestroyLocalOscHandler',keep); }
        } finally {
          if (handler) await native('DestroyLocalOscHandler',handler).catch(()=>{});
          await nativeState('close');
          await write(original);
        }
      });

  await probe('windows-audit-midi-live-delay',['CreateMIDIOutput'],
    'Observes a live timing update on the same SDK streaming MIDI device.',async (sdk,mode)=>{
      if(!midiLoopback) blocked('A private loopback driver is required.');
      let index=-1;
      for(let i=0;i<await native('GetNumMIDIOutputs');++i) {
        if((await native('GetMIDIOutputName',i,null,256)).out.nameout==='ReaWeb SDK Private Preview') {index=i;break;}
      }
      check(index>=0,'private MIDI device enumerated');
      const ref=step=>reference('probe-midi-live-delay '+step);
      const recorded=async key=>{
        const capture=await reaper.fs.readText('sdk-midi-loopback.txt').then(JSON.parse,()=>[]);
        return capture.find(([,bytes])=>bytes[0]===0xbe&&bytes[1]===key&&bytes[2]===66)??null;
      };
      const delays=[0,18000,0];
      const base=mode==='run'?70:50;
      const observe=async (key,send)=>{
        const start=performance.now();
        await send();
        await until(()=>recorded(key),Boolean,'MIDI message appears on private wire',70);
        return Math.round(performance.now()-start);
      };
      const direct=[], bridge=[];
      try {
        same(await ref('open '+index),'opened','SDK opens one streaming output');
        for(const [n,delay] of delays.entries()) {
          const key=base+n;
          direct.push(await observe(key,async()=>{
            same(Number(await ref('send '+delay+' '+key)),delays[n-1]??0,'previous C++ delay');
          }));
        }
      } finally { await ref('close'); }
      const device=await sdk('CreateMIDIOutput',index,true,0);
      check(device?.handle,'bridge opened a streaming output');
      const method=(...args)=>resourceMethod(mode,device,...args);
      try {
        for(const [n,delay] of delays.entries()) {
          same(await method('SetStreamDelay',delay),delays[n-1]??0,'previous delay');
          const key=base+8+n;
          await method('BeginBlock');
          await method('Send',0xbe,key,66,128);
          bridge.push(await observe(key,()=>method('EndBlock',512,48000,120)));
        }
      } finally { await reaper.native.release(device); }
      same(await method('SetStreamDelay',0).then(()=>null,error=>error.code),'INVALID_HANDLE','released output cannot be mutated');
      const additional=times=>times[1]-Math.max(times[0],times[2]);
      check(additional(direct)>75&&additional(bridge)>75,
        'delay must be visible on wire: '+JSON.stringify({direct,bridge}));
      return {direct,bridge,configuredHundredthsMs:18000};
    });

  await probe('windows-audit-midi-output-stream',['CreateMIDIOutput'],
    'Captures both immediate and streaming MIDI from the private virtual output and the C++ SDK reference.',async (sdk,mode)=>{
      if (!midiLoopback) blocked('The private Windows MIDI receiver is required.');
      let index=-1;
      for (let i=0;i<await native('GetNumMIDIOutputs');++i) {
        if ((await native('GetMIDIOutputName',i,null,256)).out.nameout==='ReaWeb SDK Private Preview') {
          index=i; break;
        }
      }
      if (index<0) blocked('REAPER did not enumerate the private virtual output.');
      const observed=[];
      const received=async key=>{
        const capture=await reaper.fs.readText('sdk-midi-loopback.txt').then(JSON.parse,()=>[]);
        return capture.filter(([,bytes])=>JSON.stringify(bytes)===JSON.stringify([0xbe,key,67])).length;
      };
      for (const stream of [false,true]) {
        const key=20+(mode==='run' ? 8 : 0)+(stream ? 2 : 0);
        try {
          const result=await reference(`probe-midi-wire ${index} ${+stream} ${key}`);
          if (result!=='sent') blocked('The C++ SDK could not open the private '+(stream?'streaming':'immediate')+' output.');
          await until(()=>received(key),n=>n===1,'C++ packet on private wire',60);
        } finally { await reference('probe-midi-wire close'); }
        const device=await sdk('CreateMIDIOutput',index,stream,stream ? 125 : null);
        check(device,'bridge opened the private device');
        const method=(...args)=>resourceMethod(mode,device,...args);
        try {
          if (stream) await method('BeginBlock');
          await method('Send',0xbe,key+1,67,stream ? 128 : -1);
          if (stream) await method('EndBlock',512,48000,120);
          await until(()=>received(key+1),n=>n===1,'bridge packet on private wire',60);
        } finally { await reaper.native.release(device); }
        same(await method('BeginBlock').then(()=>null,e=>e.code),'INVALID_HANDLE','released MIDI output');
        observed.push({stream,referenceKey:key,bridgeKey:key+1,delayHundredthsMs:stream ? 125 : null});
      }
      return observed;
    });

  await probe('windows-audit-menu-context',['AddCustomizableMenu'],
    'Compares an untitled context menu registration and its host lookup against C++.',async (sdk,mode)=>{
      const direct=(await reference('probe-queue-menu '+mode)).split(' ').map(Number);
      same(direct[0],1,'SDK context menu registration');
      const id='context-'+mode;
      const ids=menuPrefixes.map(prefix=>prefix+'_'+id);
      const lookup=()=>Promise.all(ids.map(async full=>(await native('Menu_GetHash',full,0,null,128)).out.hashOut));
      const before=await lookup();
      same(await sdk('AddCustomizableMenu',id,null,null,false),true,'register untitled menu');
      const after=await lookup();
      same(await sdk('AddCustomizableMenu',id,null,null,false),false,'duplicate entry-local ID');
      if (!direct[1] || !after.some((hash,i)=>hash!==before[i]))
        blocked('The host accepted the untitled registration, but Menu_GetHash does not distinguish the registered empty menu from an unknown ID.');
      return {inMainMenu:false,hostLookup:true,duplicateRejected:true};
    });

  await probe('windows-audit-script-midi',['AddRemoveReaScript'],
    'Adds and removes an isolated Lua action in the MIDI editor section after native confirmation.',async (sdk,mode)=>{
      same(await reference('probe-script-midi '+mode),'true','SDK MIDI editor action registration and removal');
      const path=directory.replaceAll('\\','/')+'/sdk-midi-'+mode+'.lua';
      const section=await native('SectionFromUniqueID',32060);
      const command=await sdk('AddRemoveReaScript',true,32060,path,true);
      check(command>0,'registered MIDI editor script');
      const text=await native('kbd_getTextFromCmd',command,section);
      const symbol=await native('ReverseNamedCommandLookup',command);
      const lookup=symbol?.startsWith('_') ? symbol : '_'+symbol;
      check(text.includes('sdk-midi-'+mode+'.lua') && await native('NamedCommandLookup',lookup)===command,
        'script registered in the MIDI editor section');
      check(await sdk('AddRemoveReaScript',false,32060,path,true)>0,'removed MIDI editor script');
      check(!(await native('kbd_getTextFromCmd',command,section)),'script removed from MIDI action list');
      return {section:32060,registered:true,removed:true};
    });

  await probe('windows-audit-audio-hook',['Audio_RegHardwareHook'],
    'Compares managed audio hook registration and release with native callbacks on the same device.',async sdk=>{
      if (!(await native('Audio_IsRunning'))) blocked('No running audio device in the isolated REAPER process.');
      const direct=async action=>(await reference('probe-audio-hook '+action)).split(' ').map(Number);
      same((await direct('start'))[0],1,'C++ hook registered');
      let handle;
      try {
        const added=await sdk('Audio_RegHardwareHook',true,'stats');
        handle=added.out.reg;
        check(added.returnValue>0 && handle,'registered managed stats hook');
        const stats=await until(()=>reaper.native.read(handle),value=>value.blocks>0 && value.frames>0 && value.sampleRate>0,
          'actual audio callback data',30);
        const observed=await direct('status');
        check(observed[1]>0 && observed[2]>0,'C++ pre/post callbacks ran');
        same([stats.frames,stats.sampleRate],observed.slice(3),'same SDK audio block length and sample rate');
        check((await sdk('Audio_RegHardwareHook',false,handle)).returnValue>0,'managed hook removed');
        same(await reaper.native.read(handle).then(()=>null,e=>e.code),'INVALID_HANDLE','released hook handle');
        handle=null;
        const stopped=await direct('stop');
        same(stopped[0],0,'C++ hook unregistered');
        same((await direct('status')).slice(1,3),stopped.slice(1,3),'C++ callback counts stopped');
        return {frames:stats.frames,sampleRate:stats.sampleRate,blocks:stats.blocks,released:true};
      } finally {
        if(handle) await reaper.native.release(handle).catch(()=>{});
        await direct('stop');
      }
    });

  await probe('windows-audit-published-audio-hook',['Audio_RegHardwareHook'],
    'Installs the published C++ callback and checks real pre/post blocks and removal.',async sdk=>{
      if (!(await native('Audio_IsRunning'))) await native('Audio_Init');
      if (!(await native('Audio_IsRunning'))) blocked('No running audio device in the isolated REAPER process.');
      const ref=async action=>(await reference('probe-audio-hook '+action)).split(' ').map(Number);
      let hook;
      try {
        same((await ref('start'))[0],1,'C++ positive control installed');
        const direct=await until(()=>ref('status'),s=>s[1]>0&&s[2]>0,'C++ pre and post blocks');
        same((await ref('stop'))[0],0,'C++ control removed');
        same(await ref('publish'),[1],'native hook published');
        const descriptor={nativeAudioHook:'sdk-audit-audio'};
        const added=await sdk('Audio_RegHardwareHook',true,descriptor);
        hook=added.out.reg;
        check(hook&&added.returnValue>0,'REAPER registered the offered hook');
        const received=await until(()=>ref('status'),s=>s[1]>0&&s[2]>0,'published callback received pre and post blocks');
        same(received.slice(3),direct.slice(3),'same hardware frames and sample rate');
        same(await ref('withdraw'),[0],'registration pins its native callback');
        same(await sdk('Audio_RegHardwareHook',true,descriptor).then(()=>null,e=>e.code),'REGISTRATION_BUSY','same pointer cannot register twice');
        check((await sdk('Audio_RegHardwareHook',false,hook)).returnValue>0,'SDK acknowledged removal');
        hook=null;
        const stopped=await ref('status');
        same(await ref('withdraw'),[1],'publisher can withdraw after acknowledgement');
        same(await ref('status'),stopped,'no callback after removal');
        return {frames:received[3],sampleRate:received[4],pre:stopped[1],post:stopped[2],withdrawn:true};
      } finally {
        if(hook) await reaper.native.release(hook);
        await ref('stop');
        await ref('withdraw');
      }
    });

  await probe('windows-audit-published-osc',['CreateLocalOscHandler'],
    'Compares the published OSC callback and userdata with direct SDK registration.',async sdk=>{
      const ref=async action=>(await reference('probe-osc-lifetime '+action)).split(' ').map(Number);
      const mute=()=>native('GetMediaTrackInfo_Value',track,'B_MUTE');
      const set=async value=>{
        await native('SetMediaTrackInfo_Value',track,'B_MUTE',value);
        await native('CSurf_SetSurfaceMute',track,Boolean(value),null);
      };
      const initial=await mute();
      const packet=[47,116,114,97,99,107,47,49,47,109,117,116,101,0,0,0,44,102,0,0,63,128,0,0];
      let bridge;
      try {
        same((await ref('open'))[0],1,'SDK control attached');
        await set(0);
        await ref('send');
        await until(mute,n=>n===1,'SDK muted the track');
        const direct=await until(()=>ref('status'),s=>s[1]>0,'direct C++ callback has mute feedback');
        await ref('close');
        same(await ref('publish'),[1],'native receiver published');
        await set(0);
        bridge=await sdk('CreateLocalOscHandler',null,{nativeOscReceiver:'sdk-audit-osc'});
        check(bridge?.handle,'bridge attached a host OSC handler');
        same(await ref('withdraw'),[0],'callback and userdata remain retained');
        await native('SendLocalOscMessage',bridge,packet,packet.length);
        await until(mute,n=>n===1,'published receiver muted the same track');
        const received=await until(()=>ref('status'),s=>s[1]>0,'published callback has mute feedback');
        await native('DestroyLocalOscHandler',bridge);
        bridge=null;
        const removed=await ref('status');
        await set(0);
        same(await ref('status'),removed,'callback no longer receives feedback after teardown');
        same(await ref('withdraw'),[1],'destroy releases the receiver');
        return {nativeFeedback:direct[1],publishedFeedback:received[1],withdrawn:true};
      } finally {
        if(bridge) await reaper.native.release(bridge);
        await ref('close');
        await ref('withdraw');
        await set(initial);
      }
    });

  await probe('windows-audit-osc-managed-prefix',['SendLocalOscMessage'],
    'Sends the requested native byte range and compares the 1,024-byte boundary with C++.',async sdk=>{
      const ref=step=>reference('probe-osc-lifetime '+step);
      const mute=()=>native('GetMediaTrackInfo_Value',track,'B_MUTE');
      const set=value=>native('SetMediaTrackInfo_Value',track,'B_MUTE',value);
      const saved=await mute(), handler=await native('CreateLocalOscHandler',null,'queue');
      const makePacket=count=>{
        const packet=[47,116,114,97,99,107,47,49,47,109,117,116,101,0,0,0,44];
        packet.push(...Array(count).fill(102),0);
        while(packet.length%4) packet.push(0);
        for(let i=0;i<count;++i) packet.push(63,128,0,0);
        return packet;
      };
      const effect=async()=>{
        try { await until(mute,value=>value===1,'OSC dispatch',12); } catch {}
        return await mute()===1;
      };
      const offset=8,capacity=offset+1024+4;
      const buffer=await native('realloc_cmd_register_buf',null,capacity);
      try {
        check((await ref('open')).startsWith('1 '),'the direct SDK handler remains live');
        const observed=[];
        for(const count of [200,201]) {
          const packet=makePacket(count);
          await set(0);
          same(Number(await ref('sized args '+count)),packet.length,'C++ uses the same byte extent');
          const expected=await effect();
          await set(0);
          await native('method',buffer,'WriteBytes',0,[...Array(offset).fill(0xaa),...packet,1,2,3,4]);
          await sdk('SendLocalOscMessage',handler,{buffer,offset},packet.length);
          same(await effect(),expected,'managed extent matches native packet effect');
          observed.push({length:packet.length,visibleEffect:expected});
        }
        check(observed[0].visibleEffect,'positive 1,020-byte control');
        await set(0);
        const packet=makePacket(200);
        await sdk('SendLocalOscMessage',handler,[...packet,1,2,3,4],packet.length);
        check(await effect(),'inline trailing bytes remain outside the transmitted extent');
        same(await sdk('SendLocalOscMessage',handler,{buffer,offset:capacity-4},1024).then(()=>null,error=>error.code),
          'INVALID_ARGUMENT','insufficient managed extent is rejected');
        return {offset,observed};
      } finally {
        await ref('close');
        await set(saved);
        await native('DestroyLocalOscHandler',handler);
        await reaper.native.release(buffer);
      }
    });

  await probe('windows-audit-osc-address-only',['SendLocalOscMessage'],
    'Compares an OSC address-only packet and a typed playback control with native dispatch.',async sdk=>{
      const ref=step=>reference('probe-osc-lifetime '+step);
      const stop=()=>native('OnStopButton');
      const state=async()=>Boolean((await native('GetPlayState'))&1);
      const handler=await native('CreateLocalOscHandler',null,'queue');
      const packet=[47,112,108,97,121,0,0,0];
      const observe=async()=>{
        try { return await until(state,Boolean,'OSC play',7); } catch { return await state(); }
      };
      try {
        await stop();
        check((await ref('open')).startsWith('1 '),'C++ local OSC handler');
        same(Number(await ref('address-only')),packet.length,'address-only wire size');
        const direct=await observe();
        await stop();
        await sdk('SendLocalOscMessage',handler,packet,packet.length);
        const bridge=await observe();
        same(bridge,direct,'SDK address-only dispatch');
        await stop();
        const typed=[...packet,44,102,0,0,63,128,0,0];
        await sdk('SendLocalOscMessage',handler,typed,typed.length);
        check(await observe(),'typed playback positive control');
        return {bytes:packet.length,direct,bridge};
      } finally {
        await ref('close');
        await stop();
        await native('DestroyLocalOscHandler',handler);
      }
    });

  await probe('windows-audit-osc-document-budget',['SendLocalOscMessage'],
    'Compares an OSC extent beyond the former 65,504-byte bridge cap.',async sdk=>{
      const count=13104, offset=8;
      const packet=[47,116,114,97,99,107,47,49,47,109,117,116,101,0,0,0,44];
      packet.push(...Array(count).fill(102),0);
      while(packet.length%4) packet.push(0);
      for(let i=0;i<count;++i) packet.push(63,128,0,0);
      const ref=step=>reference('probe-osc-lifetime '+step);
      const mute=()=>native('GetMediaTrackInfo_Value',track,'B_MUTE');
      const set=value=>native('SetMediaTrackInfo_Value',track,'B_MUTE',value);
      const original=await mute();
      const handler=await native('CreateLocalOscHandler',null,'queue');
      const buffer=await native('realloc_cmd_register_buf',null,offset+packet.length);
      const observed=async()=>{
        try { await until(mute,value=>value===1,'OSC dispatch',10); } catch {}
        return await mute()===1;
      };
      try {
        check((await ref('open')).startsWith('1 '),'direct C++ handler is alive');
        await set(0);
        same(Number(await ref('sized args '+count)),packet.length,'same packet extent');
        const direct=await observed();
        await set(0);
        const inline=await sdk('SendLocalOscMessage',handler,packet,packet.length)
          .then(()=>null,error=>error.code);
        check(inline==='NATIVE_DATA'||inline==='NATIVE_DATA_LIMIT','oversized inline JSON is rejected by the shared payload rules');
        await set(0);
        for(let i=0;i<packet.length;i+=16384)
          await native('method',buffer,'WriteBytes',offset+i,packet.slice(i,i+16384));
        await sdk('SendLocalOscMessage',handler,{buffer,offset},packet.length);
        const managed=await observed();
        same(managed,direct,'effect matches direct C++');
        return {bytes:packet.length,direct,inline,managed};
      } finally {
        await ref('close');
        await set(original);
        await native('DestroyLocalOscHandler',handler);
        await reaper.native.release(buffer);
      }
    });

  await probe('windows-audit-osc-over-1024',['SendLocalOscMessage'],
    'Submits validated packet prefixes over 1,024 bytes and compares REAPER dispatch with C++.',async sdk=>{
      const ref=step=>reference('probe-osc-lifetime '+step);
      const mute=()=>native('GetMediaTrackInfo_Value',track,'B_MUTE');
      const set=value=>native('SetMediaTrackInfo_Value',track,'B_MUTE',value);
      const saved=await mute();
      const handler=await native('CreateLocalOscHandler',null,'queue');
      const buffer=await native('realloc_cmd_register_buf',null,1152);
      const makePacket=count=>{
        const packet=[47,116,114,97,99,107,47,49,47,109,117,116,101,0,0,0,44];
        packet.push(...Array(count).fill(102),0);
        while(packet.length%4) packet.push(0);
        for(let i=0;i<count;++i) packet.push(63,128,0,0);
        return packet;
      };
      const effect=async()=>{
        try { await until(mute,value=>value===1,'OSC dispatch',10); } catch {}
        return await mute()===1;
      };
      try {
        check((await ref('open')).startsWith('1 '),'direct SDK handler');
        const observed=[];
        for(const [kind,count] of [['args',201],['args',202],['args',208],['bundle',38]]) {
          const packet=kind==='args'?makePacket(count):[35,98,117,110,100,108,101,0,0,0,0,0,0,0,0,1];
          if(kind==='bundle') for(let i=0;i<count;++i) packet.push(0,0,0,24,...makePacket(1));
          await set(0);
          same(Number(await ref('sized '+kind+' '+count)),packet.length,'C++ byte extent');
          const direct=await effect();
          await set(0);
          await sdk('SendLocalOscMessage',handler,[...packet,0],packet.length);
          same(await effect(),direct,'inline dispatch agrees with direct SDK');
          await set(0);
          await native('method',buffer,'WriteBytes',8,[...packet,0]);
          await sdk('SendLocalOscMessage',handler,{buffer,offset:8},packet.length);
          same(await effect(),direct,'managed dispatch agrees with direct SDK');
          observed.push({kind,bytes:packet.length,muted:direct});
        }
        check(observed[0].muted,'1,024-byte positive control');
        same(await sdk('SendLocalOscMessage',handler,[47,0,0,0,44,0,0,0,0],9)
          .then(()=>null,error=>error.code),'INVALID_ARGUMENT','malformed packet validation');
        return observed;
      } finally {
        await ref('close');
        await set(saved);
        await native('DestroyLocalOscHandler',handler);
        await reaper.native.release(buffer);
      }
    });

  await probe('windows-audit-osc-sized-sdk',['SendLocalOscMessage'],
    'Compares large OSC bundles and multi-argument messages with smaller controls through the same native handler.',async sdk=>{
      const ref=step=>reference('probe-osc-lifetime '+step);
      const mute=()=>native('GetMediaTrackInfo_Value',track,'B_MUTE');
      const set=value=>native('SetMediaTrackInfo_Value',track,'B_MUTE',value);
      const saved=await mute();
      try {
        check((await ref('open')).startsWith('1 '),'native OSC handler');
        const observed=[];
        for(const [kind,count] of [['args',1],['args',2],['args',200],['args',208],['bundle',1],['bundle',36],['bundle',37]]) {
          await set(0);
          const bytes=Number(await ref(`sized ${kind} ${count}`));
          check(bytes>0,'sent native OSC input');
          try { await until(mute,value=>value===1,'native OSC mute',7); } catch {}
          observed.push({kind,count,bytes,muted:await mute()===1});
        }
        check(observed[0].muted,'single-argument positive control');
        await set(0);
        const handler=await native('CreateLocalOscHandler',null,'queue');
        try {
          const packet=[47,116,114,97,99,107,47,49,47,109,117,116,101,0,0,0,44,102,0,0,63,128,0,0];
          await sdk('SendLocalOscMessage',handler,packet,packet.length);
          await until(mute,value=>value===1,'bridge positive control');
        } finally { await native('DestroyLocalOscHandler',handler); }
        return observed;
      } finally {
        await ref('close');
        await set(saved);
      }
    });

  await probe('windows-audit-osc-large-control',['SendLocalOscMessage'],
    'Keeps the C++ handler alive across host dispatch while observing a single large string message.',async sdk=>{
      const ref=step=>reference('probe-osc-lifetime '+step);
      const name=async()=> (await native('GetSetMediaTrackInfo_String',track,'P_NAME',null,false)).out.stringNeedBig;
      const original=await name();
      const mute=await native('GetMediaTrackInfo_Value',track,'B_MUTE');
      let length=0;
      try {
        check((await ref('open')).startsWith('1 '),'live SDK handler');
        await native('SetMediaTrackInfo_Value',track,'B_MUTE',0);
        const packet=[47,116,114,97,99,107,47,49,47,109,117,116,101,0,0,0,44,102,0,0,63,128,0,0];
        const small=await native('CreateLocalOscHandler',null,'queue');
        try {
          await sdk('SendLocalOscMessage',small,packet,packet.length);
          await until(()=>native('GetMediaTrackInfo_Value',track,'B_MUTE'),v=>v===1,'small positive control');
        } finally { await native('DestroyLocalOscHandler',small); }
        length=Number(await ref('send-large'));
        try { await until(name,v=>v!==original,'SDK large message dispatched',35); } catch {}
        const actual=await name();
        return {bytes:length,changed:actual!==original,stored:actual.length,knownPrefix:actual.startsWith('zzzz')};
      } finally {
        await ref('close');
        await native('GetSetMediaTrackInfo_String',track,'P_NAME',original,true);
        await native('SetMediaTrackInfo_Value',track,'B_MUTE',mute);
      }
    });

  for (const [api,mode] of [['PeakBuild_Create','base'],['PeakBuild_CreateEx','extended']]) {
    await probe('windows-audit-peak-source-copy-'+mode,[api],
      'Compares independently built peaks and verifies that the project source stays live.',async (sdk,execution)=>{
        const expected=JSON.parse(await reference('probe-peak-source-copy '+mode));
        check(expected[1]>0 && expected[2].every(value=>value>.1),'native builder produced visible peaks');
        const audio=await audioTake(target);
        const source=await native('GetMediaItemTake_Source',audio.take);
        const before=(await native('GetMediaSourceLength',source,null)).returnValue;
        const path=directory.replaceAll('\\','/')+'/sdk-peak-bridge-'+mode+'-'+execution+'.wav';
        const args=[{copy:source},path,48000,1];
        if(mode==='extended') args.push(1);
        const builder=await sdk(api,...args);
        check(builder?.handle,'duplicate decoder became a peak builder');
        try {
          for(let i=0;i<32 && await native('method',builder,'Run');i++) {}
          const peaks=await native('method',builder,'GetPeakInfo',{channels:1,rate:10,points:4});
          same([before,peaks.points,peaks.max],expected,'real source peaks and original duration');
        } finally { await reaper.native.release(builder); }
        same((await native('GetMediaSourceLength',source,null)).returnValue,before,'releasing builder preserves borrowed take source');
        return {points:expected[1],maxima:expected[2],originalPreserved:true};
      });
  }

  await probe('windows-audit-needbig-cpp',['realloc_cmd_register_buf'],
    'Records actual C++ NeedBig allocation sizes and the host stack clear boundary.',async sdk=>{
      const raw=(await reference('probe-audit-needbig-contract native')).trim().split(/\s+/).map(Number);
      check(raw.length===10,'SDK storage and stack observations');
      const buffer=await sdk('realloc_cmd_register_buf',null,0);
      await reaper.native.release(buffer);
      return raw;
    },['call']);

  await probe('windows-audit-sdk-needbig-stack',['realloc_cmd_register_buf','realloc_cmd_ptr'],
    'Matches native NeedBig sizes, initialized prefix data, and clearing subsequent registrations.',async sdk=>{
      const [grew,large,keptExternal,shrunk,small,front,last,emptied,zero,stack]=
        (await reference('probe-audit-needbig-contract native')).trim().split(/\s+/).map(Number);
      same([grew,large,shrunk,small,front,last,emptied,zero,stack],[1,64,1,8,46,77,1,0,1],'observed native contract');
      const mode=data=>({scope:'sdk',data});
      const unrelated=await native('realloc_cmd_register_buf',[57],1);
      const before=await sdk('realloc_cmd_register_buf',mode([19]),1);
      const first=await sdk('realloc_cmd_register_buf',mode([23]),16);
      const later=await sdk('realloc_cmd_register_buf',mode(null),0);
      try {
        const size=buffer=>native('method',buffer,'Size');
        check(await sdk('realloc_cmd_ptr',first,16,64),'native growth');
        same(await size(first),large,'native allocation extent');
        same(await native('method',first,'ReadBytes',0,1),[keptExternal?23:0],'externally seeded allocation');
        const bytes=[46,0,0,0,0,0,0,77];
        await native('method',first,'WriteBytes',0,bytes);
        await native('method',first,'WriteBytes',63,[109]);
        check(await sdk('realloc_cmd_ptr',first,large,small),'native shrink');
        same(await reaper.native.read(first),bytes,'native storage preserves initialized prefix');
        check(await sdk('realloc_cmd_ptr',first,small,zero),'native zero resize');
        same(await size(first),zero,'native zero allocation extent');
        await native('realloc_cmd_clear',first);
        for(const buffer of [first,later])
          same(await reaper.native.read(buffer).then(()=>null,error=>error.code),'INVALID_HANDLE','stack suffix removed');
        same(await reaper.native.read(before),[19],'earlier native registration stays live');
        same(await reaper.native.read(unrelated),[57],'ordinary document buffer stays live');
        return {large,small,zero,front,last,stack:true};
      } finally {
        for(const buffer of [later,first,before,unrelated]) await reaper.native.release(buffer).catch(()=>{});
      }
    });

  await probe('windows-audit-evidence-clear-sdk-stack',['realloc_cmd_clear'],
    'Checks SDK stack clearing in this document while preserving independent registrations.',async sdk=>{
      const before=await native('realloc_cmd_register_buf',{scope:'sdk',data:[10]},1);
      const first=await native('realloc_cmd_register_buf',{scope:'sdk',data:[20]},1);
      const later=await native('realloc_cmd_register_buf',{scope:'sdk',data:[30]},1);
      const independent=await native('realloc_cmd_register_buf',[40],1);
      const invalid=buffer=>reaper.native.read(buffer).then(()=>null,error=>error.code);
      try {
        await sdk('realloc_cmd_clear',first);
        same(await invalid(first),'INVALID_HANDLE','original buffer invalidated');
        same(await invalid(later),'INVALID_HANDLE','later SDK registration invalidated');
        same(await reaper.native.read(before),[10],'earlier SDK registration survives');
        same(await reaper.native.read(independent),[40],'independent registration survives');
        return {earlier:true,later:false,independent:true};
      } finally {
        for(const buffer of [before,first,later,independent])
          await native('realloc_cmd_clear',buffer).catch(()=>{});
      }
    });

  await probe('windows-audit-sdk-needbig-lyrics',['realloc_cmd_register_buf'],
    'Compares host growth and the next resize against a registered C++ lyric buffer.',async sdk=>{
      const original=(await native('GetTrackMIDILyrics',track,2,null,65536)).out.bufOutWantNeedBig;
      const lyrics=Array.from({length:8},(_,i)=>'1.'+(1+i%4)+'.'+(1+Math.floor(i/4))+'\t'+String.fromCharCode(65+i).repeat(150)).join('\t')+'\t';
      const buffer=await sdk('realloc_cmd_register_buf',{scope:'sdk',data:null},8);
      try {
        check(await native('SetTrackMIDILyrics',track,2,lyrics),'seeded lyrics in the isolated project');
        const zero=JSON.parse(await reference('probe-midi-lyrics-buffer zero'));
        const expected=JSON.parse(await reference('probe-midi-lyrics-buffer all'));
        check(!zero[3]||!zero[6]||zero[4]<=1000,'zero-capacity SDK request does not produce the complete text');
        check(expected[3]&&expected[6]&&expected[4]>1000,'SDK grows a registered nonempty buffer');
        const result=await native('GetTrackMIDILyrics',track,2,buffer,8);
        const value=result.out.bufOutWantNeedBig;
        const bytes=await native('method',buffer,'ReadBytes',0,value.length+1);
        same([result.returnValue,value.length,hashBytes(bytes.slice(0,-1)),result.out.bufOutWantNeedBig_sz],
          [expected[3],expected[4],expected[5],expected[7]],'exact SDK readback and capacity');
        same(bytes.at(-1),0,'native terminating byte');
        const size=await native('method',buffer,'Size');
        check(await native('realloc_cmd_ptr',buffer,size,8),'shrink the SDK-grown registration');
        same(await reaper.native.read(buffer),bytes.slice(0,8),'SDK-owned prefix retained across the next bridge operation');
        return {length:value.length,size,terminated:true,shrink:true,zeroCapacityNative:zero.slice(3)};
      } finally {
        await native('SetTrackMIDILyrics',track,2,original);
        await native('realloc_cmd_clear',buffer);
      }
    });

  await probe('windows-audit-empty-realloc',['realloc_cmd_register_buf','realloc_cmd_ptr'],
    'Verifies the SDK null pointer and zero capacity growth mode and seeded managed ranges.',async sdk=>{
      same(await reference('probe-empty-needbig grow'),'1 64 109','C++ grows a registered null pointer');
      const empty=await sdk('realloc_cmd_register_buf',null,0);
      let copy;
      try {
        same(await reaper.native.read(empty),[],'initial empty capacity');
        check(await sdk('realloc_cmd_ptr',empty,0,64),'grow empty registration');
        const pattern=Array.from({length:64},(_,i)=>i+46);
        await native('method',empty,'WriteBytes',0,pattern);
        same(await native('method',empty,'ReadBytes',63,1),[109],'write matches final C++ offset');
        copy=await sdk('realloc_cmd_register_buf',{buffer:empty,offset:56},8);
        same(await reaper.native.read(copy),pattern.slice(56),'register copies the selected caller-owned range');
        check(await sdk('realloc_cmd_ptr',empty,64,0),'shrink managed capacity to zero');
        same(await reaper.native.read(empty),[],'empty after shrink');
        same(await reaper.native.read(copy),pattern.slice(56),'independent copy survives original resize');
        return {sdkBytes:64,sourceExtent:0,copied:8,finalByte:109};
      } finally {
        if(copy) await reaper.native.release(copy);
        await reaper.native.release(empty);
      }
    });

  await probe('windows-audit-normalization-memory',['CalculateNormalization'],
    'Compares managed immutable PCM normalization with a native WAV under entry-local media access.',async sdk=>{
      const expected=JSON.parse(await reference('probe-normalization-ranges all'));
      const frames=24000, storage=await native('realloc_cmd_register_buf',null,frames*8);
      let source;
      try {
        for(const [index,level] of [1024,8192,4096,16384].entries())
          await native('method',storage,'WriteDoubles',index*6000*8,Array(6000).fill(level/32768));
        source=await native('PCM_Source_CreateFromSimple',{channels:1,rate:48000,samples:{buffer:storage,frames}},null);
        check(source?.handle,'managed immutable PCM source');
        const gains=[];
        for (const [index,[start,end]] of [[.125,.25],[.25,.375],[0,0],[0,.5],[.125,.125]].entries()) {
          const actual=await sdk('CalculateNormalization',source,2,-12,start,end);
          near(actual,expected[index],'same native gain as WAV');
          gains.push(actual);
        }
        same(await sdk('CalculateNormalization',source,2,-12,0,.625).then(()=>null,e=>e.code),
          'INVALID_ARGUMENT','scope checks immutable duration');
        return {duration:.5,gains,hostFileAccess:false};
      } finally {
        if(source) await native('PCM_Source_Destroy',source);
        await reaper.native.release(storage);
      }
    });

  await probe('windows-audit-normalization-ranges',['CalculateNormalization'],
    'Compares bounded normalization intervals in a longer WAV snapshot with C++.',async sdk=>{
      const direct=JSON.parse(await reference('probe-normalization-ranges all'));
      check(direct[0]>0 && direct[1]>direct[0] && direct[2]<direct[0],'distinct C++ segment and full-file gains');
      const source=await native('PCM_Source_CreateFromFile','sdk-normalization.wav');
      try {
        const gains=[];
        for (const [i,[start,end]] of [[.125,.25],[.25,.375]].entries()) {
          const gain=await sdk('CalculateNormalization',source,2,-12,start,end);
          near(gain,direct[i],'bounded snapshot normalization');
          gains.push(gain);
        }
        near(await sdk('CalculateNormalization',source,2,-12,0,0),direct[2],'whole source normalization');
        near(await sdk('CalculateNormalization',source,2,-12,0,.5),direct[3],'explicit full interval');
        same(await sdk('CalculateNormalization',source,2,-12,.375,.625).then(()=>null,e=>e.code),
          'INVALID_ARGUMENT','snapshot interval guard');
        return {duration:.5,gains,fullFileGain:direct[2],explicitFullGain:direct[3],outsideSnapshotRejected:true};
      } finally { await reaper.native.release(source); }
    });

  await probe('windows-audit-entry-long-normalization',['CalculateNormalization'],
    'Normalizes a canonical WAV above the old entry-local file limit with both known time ranges.',async sdk=>{
      const direct=JSON.parse(await reference('probe-normalization-long file'));
      const source=await native('PCM_Source_CreateFromFile','sdk-audit-long.wav');
      check(source?.handle,'managed source opened without host file access');
      try {
        same((await native('GetMediaSourceLength',source,null)).returnValue,direct[0],'exact source duration');
        const actual=[];
        for(const [start,end] of [[0,0],[0,2],[8,10]]) actual.push(await sdk('CalculateNormalization',source,2,-12,start,end));
        check(actual[1]>actual[2],'positive gain contrast between both sections');
        actual.forEach((value,index)=>near(value,direct[index+1],'native gain for the same interval'));
        return {bytes:2304044,seconds:direct[0],gains:actual,hostFileGrant:false};
      } finally { await native('PCM_Source_Destroy',source); }
    });

  await probe('windows-audit-entry-chunked-wave',['CalculateNormalization'],
    'Compares scoped normalization of integer PCM WAV with padded metadata chunks and an extended fmt chunk.',async sdk=>{
      const expected=JSON.parse(await reference('probe-normalization-long file'));
      const source=await native('PCM_Source_CreateFromFile','sdk-audit-long.wav');
      check(source?.handle,'scoped channel opened the chunked WAV');
      try {
        const actual=[];
        same((await native('GetMediaSourceLength',source,null)).returnValue,expected[0],'native WAV duration');
        for(const [start,end] of [[0,0],[0,2],[8,10]]) actual.push(await sdk('CalculateNormalization',source,2,-12,start,end));
        actual.forEach((gain,index)=>near(gain,expected[index+1],'native normalization after metadata stripping'));
        check(actual[1]>actual[2],'separate waveform sections have distinct gains');
        return {duration:expected[0],gain:actual,fmtBytes:18,hostFileGrant:false};
      } finally { await native('PCM_Source_Destroy',source); }
    });

  await probe('windows-audit-entry-wave-formats',['CalculateNormalization'],
    'Compares all six normalization modes for entry-local PCM8, float32, float64 and extensible WAV.',async sdk=>{
      const rows=[];
      for(const format of ['pcm8','float32','float64','extensible']) {
        const [duration,...expected]=JSON.parse(await reference('probe-normalization-long '+format));
        const source=await native('PCM_Source_CreateFromFile',`sdk-normalization-${format}.wav`);
        check(source?.handle,'scoped decoder opened the WAV');
        try {
          near((await native('GetMediaSourceLength',source,null)).returnValue,duration,'native file duration');
          const actual=[];
          for(let mode=0;mode<6;++mode) {
            const gain=await sdk('CalculateNormalization',source,mode,-12,0,0);
            near(gain,expected[mode],`native normalization mode ${mode}`);
            actual.push(gain);
          }
          check(actual.every(value=>Number.isFinite(value)&&value>0),'native normalization gains are usable');
          rows.push({format,duration,gain:actual});
        } finally { await native('PCM_Source_Destroy',source); }
      }
      same(await native('PCM_Source_CreateFromFile','sdk-normalization-nan.wav').then(()=>null,e=>e.code),
        'INVALID_ARGUMENT','non-finite float content is rejected before opening the host decoder');
      return {sources:rows,hostFileGrant:false};
    });

  await probe('windows-audit-authorized-normalization-flac',['CalculateNormalization'],
    'Tests all normalization modes and separate intervals from a FLAC created by the native SDK.',async sdk=>{
      const [duration,...expected]=JSON.parse(await reference('probe-normalization-long flac'));
      const source=await native('PCM_Source_CreateFromFile',directory+'/sdk-normalization-native.flac');
      try {
        near((await native('GetMediaSourceLength',source,null)).returnValue,duration,'FLAC duration');
        const all=[];
        for(let mode=0;mode<6;++mode) all.push(await sdk('CalculateNormalization',source,mode,-12,0,0));
        for(const [start,end] of [[.25,1],[3,3.75]]) all.push(await sdk('CalculateNormalization',source,2,-12,start,end));
        check(all[6]>all[7] && all.every(value=>Number.isFinite(value)&&value>0),'FLAC has measurable and distinct source ranges');
        all.forEach((value,index)=>near(value,expected[index],'matches direct SDK normalization'));
        return {codec:'FLAC',duration,modes:6,ranges:all.slice(-2)};
      } finally { await native('PCM_Source_Destroy',source); }
    });

  await probe('windows-audit-normalization-empty',['CalculateNormalization'],
    'Matches the SDK equal-bound behavior on a longer snapshot.',async sdk=>{
      const source=await native('PCM_Source_CreateFromFile','sdk-normalization.wav');
      try {
        const args=[source,2,-12,.125,.125];
        const direct=JSON.parse(await reference('probe-normalization-ranges all'))[4];
        const result=await sdk('CalculateNormalization',...args);
        near(result,direct,'C++ equal-bound behavior');
        return {equalBounds:result,cpp:direct};
      } finally { await reaper.native.release(source); }
    });

  for (const [label,api] of [['double','CalculatePeaks'],['float','CalculatePeaksFloatSrcPtr']])
    await probe('windows-audit-peaks-managed-'+label,[api],
      'Compares stereo peaks from a PCM buffer larger than 1 MiB with C++.',async sdk=>{
        const expected=JSON.parse(await reference('probe-peaks-managed wide-'+label));
        check(expected[1]===2 && expected[2].length===4 && expected[2][2]>.5,'native two-channel extrema');
        const frames=140000, count=2*frames, width=label==='float' ? 4 : 8;
        const buffer=await native('realloc_cmd_register_buf',[],count*width);
        const rate=96000;
        const config={channels:2,rate:rate*2/frames,start:.75,points:2,sampleRate:rate};
        const input={channels:2,rate,start:.75,samples:{buffer,frames}};
        const stage=new Uint8Array(4*width);
        const view=new DataView(stage.buffer);
        try {
          for (const pos of [0,frames*width]) {
            for(let j=0;j<stage.length;j+=width) {
              const i=(pos+j)/width, negative=(i&2)===0, second=i>=count/2;
              const value=(i&1)===0 ? negative ? -.25 : second ? .75 : .5 : negative ? second ? -.5 : -.75 : .125;
              if (width===4) view.setFloat32(j,value,true);
              else view.setFloat64(j,value,true);
            }
            await native('method',buffer,'WriteBytes',pos,Array.from(stage));
          }
          const result=await sdk(api,input,config);
          const block=result.out.pksBlock;
          same([result.returnValue,block.points,block.max,block.min],expected,'native stereo peaks');
          same(await sdk(api,{...input,samples:{buffer,frames:frames+1}},config).then(()=>null,e=>e.code),
            'INVALID_ARGUMENT','reject excess buffer extent');
          if (width===4) view.setFloat32(0,NaN,true);
          else view.setFloat64(0,NaN,true);
          await native('method',buffer,'WriteBytes',0,Array.from(stage.subarray(0,width)));
          same(await sdk(api,input,config).then(()=>null,e=>e.code),'INVALID_ARGUMENT','reject nonfinite PCM');
          return {frames,bytes:count*width,peaks:block.max,minima:block.min};
        } finally { await native('realloc_cmd_clear',buffer); }
      });

  await probe('windows-audit-mergesort-ranges', ['__mergesort'],
    'Compares disjoint document ranges and SDK-owned scratch with native stable sorting.', async (sdk,mode,record) => {
      check(reference,'native C++ observer is required');
      const [withScratch,automatic,largeOrder]=JSON.parse(await reference('probe-mergesort-ranges all'));
      const initial=[99,98,4,1,9,2,4,3,0,4,1,5,97,96,...Array(10).fill(85),95,94];
      const buffer=await native('realloc_cmd_register_buf',initial,initial.length);
      const base={buffer,offset:2}, scratch={buffer,offset:14};
      const fields={fields:[{type:'u8',offset:0}]};
      const read=(...args)=>native('method',buffer,'ReadBytes',...args);
      const reset=()=>native('method',buffer,'WriteBytes',0,initial);
      try {
        const result=await sdk('__mergesort',base,5,2,fields,scratch);
        same(result.out.base,base,'same base range');
        same(await read(0,initial.length),withScratch,'C++ sorted bytes, scratch and guards');
        await reset();
        same((await sdk('__mergesort',base,5,2,fields,null)).out.base,base,'SDK-owned scratch');
        same(await read(0,initial.length),automatic,'C++ null scratch and guards');
        await reset();
        for (const offset of [11,17]) {
          same(await sdk('__mergesort',base,5,2,fields,{buffer,offset}).then(()=>null,e=>e.code),
            'INVALID_ARGUMENT','overlapping or short scratch');
          same(await read(0,initial.length),initial,'validation preserves both ranges');
        }
        const adjacent=await sdk('__mergesort',base,5,2,fields,{buffer,offset:12});
        same(adjacent.out.base,base,'touching ranges do not overlap');
        same(await read(2,10),automatic.slice(2,12),'stable order with adjacent scratch');
        if (mode==='run') {
          await reset();
          const custom=(body)=>reaper.native.run(`return __mergesort(input.base,5,2,${body},input.scratch)`,{base,scratch});
          same(await custom('() => {throw Error("invalid comparison")}').then(()=>null,e=>e.code),
            'NATIVE_JS_ERROR','comparator failure');
          same(await read(0,initial.length),initial,'failed callback leaves both ranges intact');
          const sorted=await custom('(a,b) => a[0]-b[0]');
          record('__mergesort',[base,5,2,'JS comparator',scratch],sorted);
          same(await read(0,initial.length),withScratch,'C++ parity for the JS comparator');
        }
      } finally { await native('realloc_cmd_clear',buffer); }
      const count=36,width=32768,capacity=count*width;
      const large=await native('realloc_cmd_register_buf',[],capacity);
      try {
        for (let i=0;i<count;++i) {
          await native('method',large,'WriteBytes',i*width,[(count-1-i)>>1]);
          await native('method',large,'WriteBytes',(i+1)*width-1,[i+64]);
        }
        const sorted=await sdk('__mergesort',large,count,width,fields,null);
        same(sorted.out.base,large,'managed handle larger than 1 MiB');
        const order=[];
        for (let i=0;i<count;++i) {
          order.push(...await native('method',large,'ReadBytes',i*width,1));
          order.push(...await native('method',large,'ReadBytes',(i+1)*width-1,1));
        }
        same(order,largeOrder,'C++ record order, stable tags and tails above 1 MiB');
        same(await sdk('__mergesort',large,count+1,width,fields,null).then(()=>null,e=>e.code),
          'INVALID_ARGUMENT','extent beyond the allocation');
        return {withScratch,automatic,adjacent:true,rollback:mode==='run',bytesSorted:capacity,recordCount:count};
      } finally { await native('realloc_cmd_clear',large); }
    });

  await probe('windows-audit-item-edit-active', ['GetItemEditingTime2'],
    'Attempts an app-local arrange gesture and compares the live SDK edit source and lifetime.', async sdk => {
      check(reference, 'native C++ observer is required');
      const audio=await audioTake(target,false,'source.wav',2);
      const height=await native('GetMediaTrackInfo_Value',target,'I_HEIGHTOVERRIDE');
      try {
        await native('SetMediaItemSelected',item,false);
        await native('SetMediaItemSelected',audio.item,true);
        await native('SetMediaTrackInfo_Value',target,'I_HEIGHTOVERRIDE',110);
        await native('GetSet_ArrangeView2',0,true,0,0,0,6);
        await native('TrackList_AdjustWindows',true);
        await native('UpdateArrange');
        const posted=await reference('probe-item-edit-gesture edge');
        if (posted!=='posted') blocked('The SDK edit fixture could not target the audio item: '+posted);
        let expected;
        for (let attempt=0;attempt<5;++attempt) {
          expected=JSON.parse(await reference('probe-item-edit-active all'));
          if (expected[1] && expected[2]) break;
        }
        if (!expected[1] || !expected[2] || !expected[3])
          blocked('The host did not report a usable live source through C++ during the app-local gesture: '+JSON.stringify(expected));
        const actual=await sdk('GetItemEditingTime2',null,null);
        near(actual.returnValue,expected[0],'SDK reported active edit time');
        same(actual.out.flagsOut,expected[1],'active SDK edit flags');
        const handle=actual.out.which_itemOut;
        check(handle?.handle,'active edit source handle');
        const type=(await native('GetMediaSourceType',handle,null,128)).out.typebufOut;
        check(type.length>0,'edit source can be read while the gesture is active');
        await reference('probe-item-edit-gesture release');
        await until(async()=>JSON.parse(await reference('probe-item-edit-active all')),value=>!value[2],
          'native edit source expires on release');
        let errorCode='';
        try { await native('GetMediaSourceType',handle,null,128); }
        catch (error) { errorCode=error.code; }
        same(errorCode,'INVALID_HANDLE','released edit source token');
        return {time:actual.returnValue,flags:actual.out.flagsOut,type,invalidated:true};
      } finally {
        await reference('probe-item-edit-gesture release');
        await native('DeleteTrackMediaItem',target,audio.item);
        await native('SetMediaTrackInfo_Value',target,'I_HEIGHTOVERRIDE',height);
        await native('TrackList_AdjustWindows',true);
      }
    });

  await probe('windows-audit-evidence-item-fade-edit',['GetItemEditingTime2'],
    'Observes the native source and edit flags during a real arrange fade gesture.',async sdk=>{
      const audio=await audioTake(target,false,'source.wav',2);
      const height=await native('GetMediaTrackInfo_Value',target,'I_HEIGHTOVERRIDE');
      const capture=()=>reference('probe-item-edit-active all').then(JSON.parse);
      try {
        await native('SetMediaItemSelected',item,false);
        await native('SetMediaItemSelected',audio.item,true);
        await native('SetMediaItemInfo_Value',audio.item,'D_FADEOUTLEN',.125);
        await native('SetMediaTrackInfo_Value',target,'I_HEIGHTOVERRIDE',110);
        await native('GetSet_ArrangeView2',0,true,0,0,0,6);
        await native('TrackList_AdjustWindows',true);
        await native('UpdateArrange');
        const began=await reference('probe-item-edit-gesture fade');
        if(began!=='posted') blocked('No actionable fade handle. '+began);
        let expected;
        for(let i=0;i<4;i++) {
          expected=await capture();
          if(expected[1]&2 && expected[2]) break;
        }
        const actual=await sdk('GetItemEditingTime2',null,null);
        if(!(expected[1]&2) || !expected[2] || !expected[3]) {
          await reference('probe-item-edit-gesture release');
          const fadeLength=await native('GetMediaItemInfo_Value',audio.item,'D_FADEOUTLEN');
          blocked('No positive native fade source. '+JSON.stringify({native:expected,bridge:actual,fadeLength}));
        }
        near(actual.returnValue,expected[0],'native fade edit time');
        same(actual.out.flagsOut,expected[1],'native fade flags');
        const source=actual.out.which_itemOut;
        check(source?.handle,'active fade source can be represented');
        check((await native('GetMediaSourceType',source,null,64)).out.typebufOut,'read the current edit source');
        await reference('probe-item-edit-gesture release');
        same(await native('GetMediaSourceType',source,null,64).then(()=>null,error=>error.code),'INVALID_HANDLE','released edit source expired');
        return {time:actual.returnValue,flags:actual.out.flagsOut,expired:true};
      } finally {
        await reference('probe-item-edit-gesture release');
        await native('DeleteTrackMediaItem',target,audio.item);
        await native('SetMediaTrackInfo_Value',target,'I_HEIGHTOVERRIDE',height);
      }
    });

  await probe('windows-audit-evidence-item-visible-edit',['GetItemEditingTime2'],
    'Tracks a real edge edit on the first visible track and validates the SDK source lifetime.',async sdk=>{
      const audio=await audioTake(track,false,'source.wav',1.25);
      const height=await native('GetMediaTrackInfo_Value',track,'I_HEIGHTOVERRIDE');
      const read=()=>reference('probe-item-edit-active all').then(JSON.parse);
      try {
        await native('SelectAllMediaItems',0,false);
        await native('SetOnlyTrackSelected',track);
        await native('SetMediaItemSelected',audio.item,true);
        await native('SetMediaTrackInfo_Value',track,'I_HEIGHTOVERRIDE',140);
        await native('GetSet_ArrangeView2',0,true,0,0,0,4);
        await native('TrackList_AdjustWindows',true);
        await native('UpdateItemInProject',audio.item);
        await native('UpdateArrange');
        const section=await native('SectionFromUniqueID',0);
        const scroll=await native('kbd_getTextFromCmd',40913,section);
        if(/scroll.+selected tracks/i.test(scroll||'')) await native('Main_OnCommand',40913,0);
        const began=await reference('probe-item-edit-gesture edge');
        if(began!=='posted') blocked('Visible track had no actionable item edge. '+began);
        let expected;
        for(let i=0;i<5;i++) {
          expected=await read();
          if((expected[1]&1) && expected[2]) break;
        }
        if(!(expected[1]&1) || !expected[2] || !expected[3]) {
          await reference('probe-item-edit-gesture release');
          const length=await native('GetMediaItemInfo_Value',audio.item,'D_LENGTH');
          blocked('No positive native edit source. '+JSON.stringify({expected,lengthChanged:length!==1.25,length}));
        }
        const actual=await sdk('GetItemEditingTime2',null,null);
        same(actual.out.flagsOut,expected[1],'native edit flags');
        near(actual.returnValue,expected[0],'native edit position');
        const source=actual.out.which_itemOut;
        check(source?.handle,'live source handle');
        check((await native('GetMediaSourceType',source,null,128)).out.typebufOut,'live source readable');
        await reference('probe-item-edit-gesture release');
        same(await native('GetMediaSourceType',source,null,128).then(()=>null,error=>error.code),'INVALID_HANDLE','source expired');
        return {flags:actual.out.flagsOut,time:actual.returnValue,expired:true};
      } finally {
        await reference('probe-item-edit-gesture release');
        await native('DeleteTrackMediaItem',track,audio.item);
        await native('SetMediaTrackInfo_Value',track,'I_HEIGHTOVERRIDE',height);
      }
    });

  for(const [name,gesture,action,property] of [
    ['item-body-unsnapped','body','1 m','D_POSITION'],
    ['item-slip-relative','slip','Move item contents','D_STARTOFFS'],
    ['item-drag-external-move','external-move','1 m','D_POSITION'],
    ['item-drag-external-edge','external-edge','1 m','D_LENGTH'],
    ['item-drag-external-fade','external-fade','1 m','D_FADEOUTLEN'],
    ['item-drag-external-slip','external-slip','Move item contents','D_STARTOFFS'],
  ]) await probe('windows-audit-evidence-'+name,['GetItemEditingTime2'],
    'Checks the source during an actual arrange edit with snapping disabled.',async (sdk,mode)=>{
      const audio=await audioTake(track,false,'source.wav',1.25);
      const height=await native('GetMediaTrackInfo_Value',track,'I_HEIGHTOVERRIDE');
      const context='MM_CTX_ITEM';
      const mouseAction=async(key=context)=>(await native('GetMouseModifier',key,0,null,256)).out.actionOut;
      const priorAction=await mouseAction();
      const slip=property==='D_STARTOFFS';
      const editTarget=slip?audio.take:audio.item;
      const readValue=()=>native(slip?'GetMediaItemTakeInfo_Value':'GetMediaItemInfo_Value',editTarget,property);
      const flag=property==='D_LENGTH'?1:property==='D_FADEOUTLEN'?2:slip?8:4;
      const external=gesture.startsWith('external-');
      const itemBottom='MM_CTX_ITEMBOTTOM';
      const priorBottom=external?await mouseAction(itemBottom):null;
      let restoreLocking=false;
      const request='sdk-item-drag-'+gesture.slice('external-'.length)+'-'+mode+'.json';
      const state=async()=>{
        const snapshot=await reaper.fs.readText('sdk-ui.json').then(JSON.parse).catch(()=>({}));
        return snapshot.events?.['windows-audit-evidence-'+name+' '+mode+':external']??{};
      };
      let coordinates;
      const release=async()=>{
        if(coordinates) {
          await reaper.fs.writeText(request,JSON.stringify(['release',...coordinates]),{overwrite:true});
          await until(state,value=>value.phase==='released','external arrange button released');
          coordinates=null;
        }
        await reference('probe-item-edit-gesture release');
      };
      try {
        if(external && !await reaper.fs.readText('sdk-ui.json').catch(()=>'')) blocked('Requires the Windows window observer.');
        if(slip) await native('SetMediaItemTakeInfo_Value',audio.take,property,external?0.65:0.2);
        if(flag===2) await native('SetMediaItemInfo_Value',audio.item,property,.08);
        await native('SelectAllMediaItems',0,false);
        await native('SetOnlyTrackSelected',track);
        await native('SetMediaItemSelected',audio.item,true);
        await native('SetMediaTrackInfo_Value',track,'I_HEIGHTOVERRIDE',140);
        await native('SetMouseModifier',context,0,action);
        if(external) {
          await native('SetMediaItemInfo_Value',audio.item,'C_LOCK',0);
          await native('SetMouseModifier',itemBottom,0,action);
        }
        const assigned=await mouseAction();
        if(slip && (!assigned || assigned==='1 m')) blocked('The host did not assign the slip action. '+assigned);
        const section=await native('SectionFromUniqueID',0);
        if(external && /lock/i.test(await native('kbd_getTextFromCmd',1135,section)) &&
           await native('GetToggleCommandStateEx',0,1135)===1) {
          await native('Main_OnCommand',1135,0);
          restoreLocking=true;
        }
        if(!/snap/i.test(await native('kbd_getTextFromCmd',1157,section))) blocked('Host snap toggle unavailable.');
        if(await native('GetToggleCommandStateEx',0,1157)===1) await native('Main_OnCommand',1157,0);
        same(await native('GetToggleCommandStateEx',0,1157),0,'host item snapping disabled');
        await native('GetSet_ArrangeView2',0,true,0,0,0,4);
        await native('TrackList_AdjustWindows',true);
        await native('UpdateItemInProject',audio.item);
        await native('UpdateArrange');
        const before=await readValue();
        const started=await reference('probe-item-edit-gesture '+gesture);
        if(external) {
          if(!started.startsWith('[')) blocked('No usable arrange point for the external drag. '+started);
          coordinates=JSON.parse(started);
          await reaper.fs.writeText(request,JSON.stringify(['start',...coordinates]),{overwrite:true});
          await until(state,value=>value.phase==='held','external pointer is stationary with the button held');
        } else if(started!=='posted') blocked('Could not start a scoped item drag. '+started);
        const states=[];
        for(let i=0;i<(external?14:5);i++) {
          const state=JSON.parse(await reference('probe-item-edit-active '+gesture));
          states.push(state);
          if((state[1]&flag) && (external || state[2])) break;
          await new Promise(resolve=>setTimeout(resolve,160));
        }
        const expected=states.at(-1);
        if(!(expected[1]&flag) || (!external && !expected[2])) {
          const pointer=external?await state():undefined;
          await release();
          const after=await readValue();
          blocked('No native source for the tested item edit. '+JSON.stringify({states,assigned,property,before,after,pointer}));
        }
        const result=await sdk('GetItemEditingTime2',null,null);
        near(result.returnValue,expected[0],'native item edit time');
        same(result.out.flagsOut,expected[1],'native item move flag');
        const source=result.out.which_itemOut;
        if(expected[2]) {
          check(expected[3] && source?.handle,'active native media source');
          check((await native('GetMediaSourceType',source,null,64)).out.typebufOut,'active edit source readable');
        } else same(source,null,'the host supplied no source for this edit');
        if(external) {
          const omit={omit:true};
          const [timeWithoutFlags,sameSource,timeWithoutSource,onlyFlags,timeWithoutEither]=expected[5];
          const onlySource=await sdk('GetItemEditingTime2',null,omit);
          const onlyState=await sdk('GetItemEditingTime2',omit,null);
          const neither=await sdk('GetItemEditingTime2',omit,omit);
          near(onlySource.returnValue,timeWithoutFlags,'C++ with only source output');
          near(onlyState.returnValue,timeWithoutSource,'C++ with only flags output');
          near(neither.returnValue,timeWithoutEither,'C++ with both outputs omitted');
          same([onlySource.out.flagsOut,onlyState.out.which_itemOut,onlyState.out.flagsOut,
            neither.out.which_itemOut,neither.out.flagsOut],[null,null,onlyFlags,null,null],'C++ optional edit outputs');
          if(sameSource) same(onlySource.out.which_itemOut,source,'same source when flags are omitted');
        }
        await release();
        if(source) same(await native('GetMediaSourceType',source,null,64).then(()=>null,error=>error.code),
          'INVALID_HANDLE','source expires');
        const after=await readValue();
        check(after!==before,'the arrange edit was applied');
        return {expected,property,before,after,expired:!!source};
      } finally {
        await release();
        await native('SetMouseModifier',context,0,priorAction);
        if(external) await native('SetMouseModifier',itemBottom,0,priorBottom);
        if(restoreLocking) await native('Main_OnCommand',1135,0);
        await native('DeleteTrackMediaItem',track,audio.item);
        await native('SetMediaTrackInfo_Value',track,'I_HEIGHTOVERRIDE',height);
      }
    });

  await probe('windows-audit-midi-lyrics-owned-growth', ['GetTrackMIDILyrics'],
    'Checks native lyric growth into a document buffer, exact bytes, and reuse of the same handle.', async sdk => {
      check(reference, 'native C++ observer is required');
      const lyrics=Array.from({length:8},(_,i)=>
        '1.'+(1+i%4)+'.'+(1+Math.floor(i/4))+'\t'+String.fromCharCode(65+i).repeat(150)
      ).join('\t')+'\t';
      check(await native('SetTrackMIDILyrics',track,2,lyrics),'seeded lyrics');
      const expected=JSON.parse(await reference('probe-midi-lyrics-buffer all'));
      check(expected[3] && expected[6] && expected[4]>1000,'native SDK grew the matching buffer');
      const buffer=await native('realloc_cmd_register_buf',[],8);
      try {
        const value=await sdk('GetTrackMIDILyrics',track,2,buffer,8);
        const {bufOutWantNeedBig:text,bufOutWantNeedBig_sz:size}=value.out;
        let digest=2166136261;
        for (let i=0;i<text.length;++i) digest=Math.imul(digest^text.charCodeAt(i),16777619);
        same([value.returnValue,text.length,digest>>>0,size],[expected[3],expected[4],expected[5],expected[7]],
          'complete C++ lyric result');
        const capacity=Math.max(text.length+1,size);
        const bytes=await native('method',buffer,'ReadBytes',0,capacity);
        same(bytes,[...new TextEncoder().encode(text),0],'managed copy retains full text and terminator');
        const again=await sdk('GetTrackMIDILyrics',track,2,buffer,capacity);
        same([again.returnValue,again.out.bufOutWantNeedBig],[true,text],'same handle remains reusable');
        check(await native('realloc_cmd_ptr',buffer,capacity,300000),'grow the document buffer above 256 KiB');
        const large=await sdk('GetTrackMIDILyrics',track,2,buffer,300000);
        same([large.returnValue,large.out.bufOutWantNeedBig],[true,text],'same handle at a 300000-byte capacity');
        return {length:text.length,hostSize:size,digest:digest>>>0,capacity,reused:true,largeCapacity:300000};
      } finally { await native('realloc_cmd_clear',buffer); }
    });

  await probe('windows-audit-lice-clip-representable', ['LICE_ClipLine'],
    'Compares large rejected and extrapolated lines whose actual C++ operations are representable.', async sdk => {
      check(reference, 'native C++ observer is required');
      const expected=JSON.parse(await reference('probe-lice-clip-representable all'));
      const inputs=[
        [5,8,6,20,0,0,-2000000000,100],
        [1000001,20,-1000001,21,0,0,-100000000,100],
        [-2147483647,-9,0,-9,0,0,32,10],
      ];
      same(expected,[[false,5,8,6,20],[false,-100000001,70,-1000001,21],[false,-2147483647,-9,0,-9]],
        'C++ rejection and endpoint writeback controls');
      const actual=[];
      for (const args of inputs) {
        const result=await sdk('LICE_ClipLine',...args);
        const {pX1Out,pY1Out,pX2Out,pY2Out}=result.out;
        actual.push([result.returnValue,pX1Out,pY1Out,pX2Out,pY2Out]);
      }
      same(actual,expected,'representable clipping');
      for (const args of [[1,1,-1,10,0,0,-1000000000,100],[-2147483648,0,2147483647,0,-10,-10,10,10]]) {
        let code='';
        try { await sdk('LICE_ClipLine',...args); } catch (error) { code=error.code; }
        same(code,'INVALID_ARGUMENT','actual integer overflow rejected');
      }
      return {actual,expected};
    });

  await probe('windows-audit-lice-blit-wide', ['LICE_Blit'],
    'Checks wide unscaled blits, alpha and channel-copy modes, null arguments and in-place overlap.', async sdk => {
      check(reference, 'native C++ observer is required');
      const expected=JSON.parse(await reference('probe-lice-blit-wide all'));
      const src=await native('LICE_CreateBitmap',1,12,4);
      const dst=await native('LICE_CreateBitmap',0,12,4);
      const read=async (bitmap,points)=>{
        const pixels=[];
        for (const [x,y] of points) pixels.push(await native('LICE_GetPixel',bitmap,x,y));
        return pixels;
      };
      try {
        same(expected.slice(0,4),[0xff445566,0xff203040,0xffa0b0c0,0xff4455c0],'C++ clipped copy controls');
        check(expected[4]!==0xff445566 && expected[5]===0xff445566,'C++ alpha and clipping controls');
        await native('LICE_ClearRect',src,0,0,12,4,0,0xff102030);
        await native('LICE_ClearRect',dst,0,0,12,4,0,0xff445566);
        await native('LICE_PutPixel',src,0,1,0xff203040,1,0);
        await native('LICE_PutPixel',src,3,1,0xffa0b0c0,1,0);
        await native('LICE_PutPixel',src,7,2,0x804080c0,1,0);
        await sdk('LICE_Blit',dst,src,-1000000,0,-1000002,0,1000008,3,1,0);
        await sdk('LICE_Blit',dst,src,-2200000,3,-2200001,2,2200013,1,.5,0x10000);
        await sdk('LICE_Blit',dst,src,8,2,7,2,500000,1,1,0xf0);
        await sdk('LICE_Blit',dst,null,0,0,0,0,12,4,1,0);
        await sdk('LICE_Blit',null,src,0,0,0,0,12,4,1,0);
        await sdk('LICE_Blit',dst,src,0,0,0,0,0,3,1,0);
        await sdk('LICE_Blit',dst,src,2147483647,0,-2147483648,0,12,4,1,0);
        const actual=await read(dst,[[1,1],[2,1],[5,1],[8,2],[8,3],[0,3]]);
        await sdk('LICE_Blit',src,src,1,1,0,1,500000,1,1,0);
        actual.push(...await read(src,[[1,1],[4,1]]));
        same(actual,expected,'actual unscaled blit pixels');
        return {actual,expected};
      } finally {
        await native('LICE__Destroy',dst);
        await native('LICE__Destroy',src);
      }
    });

  await probe('windows-audit-lice-blur-clipped', ['LICE_Blur'],
    'Compares clipped blur pixels across bitmap types and with overlapping source and destination.', async sdk => {
      check(reference, 'native C++ observer is required');
      const expected=JSON.parse(await reference('probe-lice-blur-clipped all'));
      check(expected[1]!==0xffa0b0c0 && expected[1]!==0xff080808 && expected[4]===0xff010203, 'C++ blur controls');
      const src=await native('LICE_CreateBitmap',1,12,5);
      const dst=await native('LICE_CreateBitmap',0,12,5);
      const read=async (bitmap,points) => {
        const pixels=[];
        for (const [x,y] of points) pixels.push(await native('LICE_GetPixel',bitmap,x,y));
        return pixels;
      };
      try {
        await native('LICE_ClearRect',src,0,0,12,5,0,0xff080808);
        await native('LICE_ClearRect',dst,0,0,12,5,0,0xff010203);
        await native('LICE_PutPixel',src,3,1,0xffa0b0c0,1,0);
        await native('LICE_PutPixel',src,8,3,0xffe04080,1,0);
        await sdk('LICE_Blur',dst,src,-2,0,-2000000,0,2000010,5);
        await sdk('LICE_Blur',dst,null,0,0,0,0,12,5);
        await sdk('LICE_Blur',null,src,0,0,0,0,12,5);
        await sdk('LICE_Blur',dst,src,0,0,0,0,0,5);
        await sdk('LICE_Blur',dst,src,-2147483648,0,0,0,12,5);
        await sdk('LICE_Blur',dst,src,0,0,2147483647,0,12,5);
        const actual=await read(dst,[[0,0],[1,1],[2,1],[6,3],[8,3]]);
        await sdk('LICE_Blur',src,src,1,-1,-800000,0,800012,5);
        actual.push(...await read(src,[[1,0],[4,0],[8,2],[11,4]]));
        same(actual,expected,'clipped and overlapping blur pixels');
        return {actual,expected};
      } finally {
        await native('LICE__Destroy',dst);
        await native('LICE__Destroy',src);
      }
    });

  await probe('windows-audit-lice-clip-degenerate', ['LICE_ClipLine'],
    'Compares rejected lines and SDK endpoint writeback for empty and reversed rectangles far from the origin.', async sdk => {
      check(reference, 'native C++ observer is required');
      const expected=JSON.parse(await reference('probe-lice-clip-degenerate all'));
      const inputs=[
        [799980,800015,800110,800015,800000,800000,800000,800060],
        [-900010,-900020,-899900,-899895,-900000,-900000,-899930,-900000],
        [999980,-749990,1000110,-749988,1000000,-750000,999970,-749940],
        [1999999990,1999999985,2000000020,2000000025,2000000000,2000000000,1999999985,1999999990],
      ];
      check(expected.some((row,i)=>JSON.stringify(row.slice(1))!==JSON.stringify(inputs[i].slice(0,4))),
        'C++ writes back a clipped endpoint even for some rejected lines');
      const actual=[];
      for (let i=0;i<inputs.length;++i) {
        const result=await sdk('LICE_ClipLine',...inputs[i]);
        const {pX1Out,pY1Out,pX2Out,pY2Out}=result.out;
        actual.push([result.returnValue,pX1Out,pY1Out,pX2Out,pY2Out]);
        same(actual[i],expected[i],'C++ endpoint writeback');
      }
      let code='';
      try { await sdk('LICE_ClipLine',1,1,-1,10,0,0,-1000000000,100); }
      catch (error) { code=error.code; }
      same(code,'INVALID_ARGUMENT','reversed edge whose extrapolation can overflow');
      return {actual,expected};
    });

  await probe('windows-audit-lice-rectangle-extents', ['LICE_BorderedRect','LICE_DrawRect','LICE_FillRect'],
    'Checks wide, clipped, reversed and zero-size rectangle geometry by comparing actual pixels.', async sdk => {
      check(reference, 'native C++ observer is required');
      const expected=JSON.parse(await reference('probe-lice-rectangle-extents all'));
      const controls=[0xff101010,0xff404040,0xff000000,0xff808080,0xff000000,0xff606060,0xff303030,0xff101010,
        0xff123400,0xff101010];
      same(expected,[controls,controls],'C++ controls in memory and system bitmaps');
      const actual=[];
      for (const mode of [0,1]) {
        const bm=await native('LICE_CreateBitmap',mode,1024,6);
        try {
          await native('LICE_ClearRect',bm,0,0,1024,6,0,0xff000000);
          await sdk('LICE_BorderedRect',bm,-800000,0,800900,5,0xff101010,0xff404040,1,0);
          await sdk('LICE_DrawRect',bm,950,4,-15,-2,0xff808080,1,0);
          await sdk('LICE_DrawRect',bm,1000,1,0,3,0xff606060,1,0);
          await sdk('LICE_BorderedRect',bm,800,4,8,0,0xff202020,0xff303030,1,0);
          await sdk('LICE_DrawRect',bm,900000,1,90,1,0xffdddddd,1,0);
          await sdk('LICE_FillRect',bm,-1000000,0,1000100,2,0xff123400,1,0);
          await sdk('LICE_FillRect',bm,99,1,0,1,0xffffffff,1,0);
          await sdk('LICE_FillRect',null,0,0,1,1,0xffffffff,1,0);
          for (const [api, args] of [
            ['LICE_DrawRect',[2147483647,2,4,1,0xffffffff,1,0]],
            ['LICE_BorderedRect',[-2147483648,0,0,1,0,0xffffffff,1,0]],
          ]) {
            let code='';
            try { await sdk(api,bm,...args); } catch (error) { code=error.code; }
            same(code,'INVALID_ARGUMENT','overflow rejected');
          }
          const observed=[];
          for (const [x,y] of [[899,2],[900,2],[901,2],[942,2],[942,3],[1000,3],[804,4],[804,3],[99,1],[100,1]])
            observed.push(await native('LICE_GetPixel',bm,x,y));
          same(observed,expected[mode],'pixels match C++ after valid and rejected draws');
          actual.push(observed);
        } finally { await native('LICE__Destroy',bm); }
      }
      return {actual,expected};
    });

  const rasterCases={
    Arc:(x,r,a,m,aa)=>[x+5,10,r,aa?-1:0,aa?2.5:6,0x804020f0,a,m,aa],
    Blit:(x,r,a,m,aa,v,t,src)=>[src,x,3,1,2,8,7,a,m],
    BorderedRect:(x,r,a,m,aa,v)=>[x,3,v===3?1:11,8,0x804020f0,0xff903010,a,m],
    Circle:(x,r,a,m,aa)=>[x+5,10,r,0x804020f0,a,m,aa],
    DrawCBezier:(x,r,a,m,aa,v,t)=>[x,3,8,1,12,17,20,8,0x804020f0,a,m,aa,t],
    DrawChar:(x,r,a,m,aa,v)=>[x,3,v===3?32:65,0x804020f0,a,m],
    DrawGlyph:(x,r,a,m)=>[x,3,0x804020f0,[0,90,255,230,10,128],3,2,a,m],
    DrawRect:(x,r,a,m,aa,v)=>[x,3,v===3?1:11,8,0x804020f0,a,m],
    DrawText:(x,r,a,m,aa,v)=>[x,3,v===3?'':v===5?'A\tB\nC':'AB',0x804020f0,a,m],
    FillCBezier:(x,r,a,m,aa,v,t)=>[x,3,8,1,12,17,20,8,v===3?3:18,0x804020f0,a,m,aa,t],
    FillCircle:(x,r,a,m,aa)=>[x+5,10,r,0x804020f0,a,m,aa],
    FillRect:(x,r,a,m,aa,v)=>[x,3,v===3?1:11,8,0x804020f0,a,m],
    FillTrapezoid:(x,r,a,m,aa,v)=>[x,11,3,6,18,v===3?3:14,0x804020f0,a,m],
    FillTriangle:(x,r,a,m,aa,v)=>[x,3,11,4,v===3?11:17,v===3?4:12,0x804020f0,a,m],
    GradRect:(x,r,a,m,aa,v)=>[x,3,11,8,.2,.4,.8,v===3?0:.3,.0125,-.025,0,.025,-.01,.02,.0125,-.015,m],
    Line:(x,r,a,m,aa,v)=>[x-.25,3.5,v===3?x-.25:20.25,v===3?3.5:12.5,0x804020f0,a,m,aa],
    LineInt:(x,r,a,m,aa,v)=>[x,3,v===3?x:20,v===3?3:12,0x804020f0,a,m,aa],
    PutPixel:(x,r,a,m)=>[x,3,0x804020f0,a,m],
    RotatedBlit:(x,r,a,m,aa,v,t,src)=>[src,x,3,11,8,1.25,2,8,7,aa?-.4:.7,aa,a,m,-.5,1],
    RoundRect:(x,r,a,m,aa,v)=>[x,3.5,11,8,v===3?0:3,0x804020f0,a,m,aa],
  };
  const rasterModes=[0,1,2,3,4,5,0x100,0x10001,0x20000,0x30100];
  const reducedRasterCases={
    Arc:(x,r,a,m,aa,v,t,src,y)=>[x+5,y,v===3?0:2,aa?-1:0,aa?2.5:6,0x804020f0,a,m,aa],
    Blit:(x,r,a,m,aa,v,t,src)=>[src,x,3,1,2,8,6,a,m],
    DrawChar:(x,r,a,m,aa,v,t,src,y)=>[x,y,v===3?32:65,0x804020f0,a,m],
    DrawText:(x,r,a,m,aa,v,t,src,y)=>[x,y,v===3?'':'A',0x804020f0,a,m],
    GradRect:(x,r,a,m,aa,v,t,src,y)=>[x,y,6,6,.2,.4,.8,v===3?0:.3,.0125,-.025,0,.025,-.01,.02,.0125,-.015,m],
    RoundRect:(x,r,a,m,aa,v,t,src,y)=>[x,y,5,5,v===3?0:2,0x804020f0,a,m,aa],
  };
  for (const [kind,args] of Object.entries(rasterCases)) {
    const api='LICE_'+kind;
    const modes=kind==='PutPixel'?['scaled']:['memory','system','scaled'];
    if (kind in reducedRasterCases || ['Arc','DrawGlyph','RotatedBlit','RoundRect'].includes(kind)) modes.push('reduced');
    if (kind==='Blit') modes.push('mixed','channels');
    if (kind==='RotatedBlit') modes.push('mixed','mirrored');
    for (const storage of modes) {
      await probe('windows-audit-evidence-raster-'+kind+'-'+storage,[api],
        'Compares the raster with C++ for clipping, blend modes, flags and geometry edges.',async sdk=>{
          const system=storage==='memory'?0:1, scale=['scaled','mixed','channels','mirrored'].includes(storage)?384:storage==='reduced'?128:0;
          const sourceScale=storage==='mixed' || (kind==='Blit' && storage==='reduced') ? 0 : scale;
          const extent=scale?24*scale/256:24;
          const bm=await native('LICE_CreateBitmap',system,24,24);
          let src;
          try {
            if(scale) same(await native('method',bm,'SetDrawingScale',scale),scale,'real scaled bitmap');
            if(kind==='Blit' || kind==='RotatedBlit') {
              src=await native('LICE_CreateBitmap',system,12,12);
              if(sourceScale) same(await native('method',src,'SetDrawingScale',sourceScale),sourceScale,'real scaled source');
              const size=sourceScale?12*sourceScale/256:12;
              const pixels=Array.from({length:size*size},(_,i)=>0x80200000+(i%size)*2560+Math.floor(i/size)*10);
              await native('method',src,'WritePixels',0,0,size,size,pixels);
            }
            const entries=[];
            const flipped=storage==='reduced' && await native('LICE__IsFlipped',bm);
            const reducedY=['Arc','RoundRect'].includes(kind) ? flipped?17:kind==='Arc'?5:3 : flipped?15:3;
            const blendModes=storage==='channels' ? [0xf0,0xf3,0xf8,0xff,0x200f3,0x200ff] : rasterModes;
            for (const [v,m] of blendModes.entries()) {
              const x=v===1?-2:v===8 && scale && kind==='PutPixel'?30:2;
              const a=v===9?0:v===8?1:.5, aa=v%2===1;
              const geometry=storage==='mirrored' ? 1 : storage==='channels' ? 2 : 0;
              const expected=(await reference('probe-audit-lice-raster '+kind+' '+system+' '+scale+' '+v+' '+sourceScale+' '+geometry)).trim().split(/\s+/).map(Number);
              same(expected.length,2,'C++ pixel data');
              await native('LICE_Clear',bm,0xff486078);
              const raster=storage==='reduced' ? reducedRasterCases[kind] ?? args : args;
              const params=storage==='mirrored'
                ? [src,12,11,v%2?-9:9,v%3?-7:7,v===4?9.25:1.25,v===6?9:2,v===4?-8:8,v===6?-7:7,aa?-.4:.7,aa,a,m,-.5,1]
                : kind==='Blit' && scale>=256?[src,x,3,1,1,8,5,a,m]:raster(x,v===3?0:5.5,a,m,aa,v,v===4?.1:v===5?16:.75,src,reducedY);
              await sdk(api,bm,...params);
              const pixels=await native('method',bm,'ReadPixels',0,0,extent,extent);
              const actual=[bitmapDigest(pixels),pixels.filter(pixel=>pixel!==0xff486078).length];
              same(actual,expected,kind+' '+storage+' variant '+v);
              entries.push(actual);
            }
            check(entries.some(([,count])=>count>0),'actual raster changes');
            return {storage,entries};
          } finally {
            if(src) await native('LICE__Destroy',src);
            await native('LICE__Destroy',bm);
          }
        });
    }
  }

  for(const kind of ['Arc','RoundRect']) await probe(
    'windows-audit-evidence-raster-'+kind+'-reduced-clipping',['LICE_'+kind],
    'Compares WDL clipping at the physical edge of a downscaled system bitmap.',async sdk=>{
      const bitmap=await native('LICE_CreateBitmap',1,24,24);
      try {
        same(await native('method',bitmap,'SetDrawingScale',128),128,'half-sized physical storage');
        const rows=[];
        for(const [variant,x] of [19,10,19,36].entries()) {
          const scaleFlag=variant===1?0x20000:0, antialias=variant!==0;
          const args=kind==='Arc'?[x,16,6,variant===2?-1:0,variant===2?7:3.5,0x804020f0,1,scaleFlag,antialias]
            :[x,12,7,12,3,0x804020f0,1,scaleFlag,antialias];
          const expected=(await reference('probe-audit-lice-raster '+kind+' 1 128 '+variant+' 0 3'))
            .trim().split(/\s+/).map(Number);
          await native('LICE_Clear',bitmap,0xff486078);
          await sdk('LICE_'+kind,bitmap,...args);
          const pixels=await native('method',bitmap,'ReadPixels',0,0,12,12);
          const actual=[bitmapDigest(pixels),pixels.filter(pixel=>pixel!==0xff486078).length];
          same(actual,expected,'same physical pixels at edge '+variant);
          rows.push(actual);
        }
        check(rows.slice(0,3).some(([,count])=>count>0),'visible edge renders');
        same(rows[3][1],0,'fully offscreen leaves physical pixels unchanged');
        return {rows};
      } finally { await native('LICE__Destroy',bitmap); }
    });

  for(const [kind,api] of [['combine','LICE_CombinePixels'],['put','LICE_PutPixel']])
    await probe('windows-audit-evidence-lice-mix-'+kind,[api],
      'Compares the WDL blend operations and flags at intermediate and endpoint alpha values.',async sdk=>{
        const background=0xff486078,foreground=0x804020f0;
        const modes=Array.from({length:6},(_,i)=>i);
        const matrix=[0,0x100,0x10000,0x10100,0x20000,0x20100,0x30000,0x30100]
          .flatMap(flags=>modes.map(mode=>[mode|flags,.5]));
        for(const alpha of [0,1]) matrix.push(...modes.map(mode=>[mode,alpha]));
        const rows=[];
        for(const system of kind==='put'?[0,1]:[0]) {
          const expected=(await reference('probe-audit-lice-mix '+kind+' '+system)).trim().split(/\s+/).map(Number);
          same(expected.length,matrix.length,'complete native mix matrix');
          const bitmap=kind==='put'?await native('LICE_CreateBitmap',system,4,4):null;
          const pixels=[];
          try {
            for(const [mode,alpha] of matrix) {
              if(bitmap) {
                await native('LICE_Clear',bitmap,background);
                await sdk(api,bitmap,1,1,foreground,alpha,mode);
                pixels.push(await native('LICE_GetPixel',bitmap,1,1));
              } else pixels.push(await sdk(api,background,foreground,alpha,mode));
            }
            same(pixels,expected,'each actual color matches the C++ mode');
            check(new Set(pixels).size>4,'distinct native blend results');
            rows.push({system,combinations:pixels.length,colors:new Set(pixels).size,digest:bitmapDigest(pixels)});
          } finally {if(bitmap) await native('LICE__Destroy',bitmap);}
        }
        return rows;
      });

  await probe('windows-audit-lice-additive-alpha', ['LICE_CombinePixels'],
    'Checks additive subtraction, gain and source alpha against C++ and rejects overflowing operations.', async sdk => {
      check(reference, 'native C++ observer is required');
      const expected=JSON.parse(await reference('probe-lice-additive-alpha all'));
      const dest=0xff486078;
      const source=0x80102030;
      const values=[[source,-1.5,1],[source,2.25,1],[source,-1.75,0x10001],[source,2.5,0x10001],[0x01000000,50000,0x10001]];
      check(expected.length===values.length && expected[0]!==dest && expected[1]!==dest &&
        expected[2]!==expected[0] && expected[3]!==expected[1], 'C++ additive effects');
      const actual=[];
      for (const args of values)
        actual.push(await sdk('LICE_CombinePixels',dest,...args));
      same(actual,expected,'actual SDK pixels');
      for (const [pixel,alpha,mode] of [[0xffffffff,40000,1],[0xffffffff,40000,0x10001],[source,-2,5]]) {
        let code='';
        try { await sdk('LICE_CombinePixels',dest,pixel,alpha,mode); } catch (error) { code=error.code; }
        same(code,'INVALID_ARGUMENT','unsafe or unvalidated mode rejected');
      }
      return {actual,expected};
    });

  await probe('windows-audit-signed-window-rect', ['EnsureNotCompletelyOffscreen'],
    'Compares correction of saved rectangles far from the monitor and near signed coordinate limits.', async sdk => {
      check(reference, 'native C++ observer is required');
      const expected = JSON.parse(await reference('probe-signed-window-rect all'));
      const inputs = [
        [-240000,-180000,-239800,-179850], [300000,240000,300200,240150],
        [-2147482648,64,-2147482448,214], [64,2147482647,264,2147482797],
      ];
      const actual = [];
      for (let i=0;i<inputs.length;++i) {
        const [corrected,work] = expected[i];
        check(corrected[2]>work[0] && corrected[0]<work[2] &&
          corrected[3]>work[1] && corrected[1]<work[3], 'C++ corrected rect is visible '+JSON.stringify(expected[i]));
        same([corrected[2]-corrected[0],corrected[3]-corrected[1]], [200,150], 'C++ saved size');
        const result=await sdk('EnsureNotCompletelyOffscreen',inputs[i]);
        same(result.out.rInOut,corrected,'saved window correction');
        actual.push(result.out.rInOut);
      }
      for (const unsafe of [[-2147483600,0,2147483600,200],[300300,0,300200,200]]) {
        let code='';
        try { await sdk('EnsureNotCompletelyOffscreen',unsafe); } catch (error) { code=error.code; }
        same(code,'INVALID_ARGUMENT','unrepresentable saved window extent');
      }
      return {actual,expected};
    });

  await probe('windows-audit-routing-name-status', ['GetTrackName','GetTrackSendName','GetTrackReceiveName'],
    'Checks the SDK empty-buffer result and the names of actual routing endpoints.', async sdk => {
      check(reference, 'native C++ observer is required');
      const expected = JSON.parse(await reference('probe-routing-name-status all'));
      const master=await native('GetMasterTrack',0);
      const queries=[
        ['GetTrackName',track],['GetTrackName',master],
        ['GetTrackSendName',track,0],['GetTrackSendName',track,0x10000000],['GetTrackReceiveName',target,0],
        ['GetTrackSendName',track,30000],['GetTrackReceiveName',target,30000],
      ];
      same(expected.map(row=>row[0]),[true,true,true,true,true,false,false],'native present and absent endpoints');
      same(expected.slice(0,2).map(row=>row[2]),['Source','MASTER'],'SDK track names');
      const actual=[];
      for (let i=0;i<queries.length;++i) {
        const [api,...args]=queries[i];
        const named=await sdk(api,...args,null,256);
        const status=await sdk(api,...args,null,0);
        const name=Object.values(named.out)[0];
        same(Object.values(status.out),[null],api+' omitted name buffer');
        actual.push([named.returnValue,status.returnValue,name]);
        same(actual[i],expected[i],api+' native status and output');
      }
      return {actual,expected};
    });

  await probe('windows-audit-routing-utf8-truncation', ['GetTrackName','GetTrackSendName','GetTrackReceiveName'],
    'Compares short UTF-8 names, keeping host bytes in document buffers and complete characters in text.', async sdk => {
      check(reference, 'native C++ observer is required');
      try {
        check(await native('GetSetMediaTrackInfo_String',track,'P_NAME','音量',true),'Unicode source name');
        check(await native('GetSetMediaTrackInfo_String',target,'P_NAME','🎵轨',true),'Unicode destination name');
        const expected=JSON.parse(await reference('probe-routing-utf8-truncation all'));
        check(expected[0].every(([ok,first,last])=>ok && first>=0xc2 && last===0),
          'C++ returned incomplete UTF-8 prefixes '+JSON.stringify(expected[0]));
        const decoder=new TextDecoder('utf-8',{fatal:true});
        const completeText=bytes=>{
          const end=bytes.indexOf(0);
          for (let length=end;length>=Math.max(0,end-3);--length) {
            try { return decoder.decode(Uint8Array.from(bytes.slice(0,length))); }
            catch { /* A short C++ buffer may split the final character. */ }
          }
          throw Error('Unexpected C++ UTF-8 bytes');
        };
        const queries=[['GetTrackName',track],['GetTrackSendName',track,0],['GetTrackReceiveName',target,0]];
        const actual=[];
        for (let capacity=2;capacity<=5;++capacity) {
          for (let i=0;i<queries.length;++i) {
            const [api,...args]=queries[i];
            const [ok,...bytes]=expected[capacity-2][i];
            const inline=await sdk(api,...args,null,capacity);
            same([inline.returnValue,inline.out.bufOut],[ok,completeText(bytes)],api+' inline prefix');
            if (capacity===3) {
              const buffer=await native('realloc_cmd_register_buf',[],capacity);
              try {
                const managed=await sdk(api,...args,buffer,capacity);
                same(managed,inline,api+' managed text');
                same(await native('method',buffer,'ReadBytes',0,capacity),bytes,api+' raw SDK bytes');
              } finally {
                await native('realloc_cmd_clear',buffer);
              }
            }
            actual.push([api,capacity,inline.out.bufOut]);
          }
        }
        return {actual,expected};
      } finally {
        await native('GetSetMediaTrackInfo_String',track,'P_NAME','Source',true);
        await native('GetSetMediaTrackInfo_String',target,'P_NAME','Target',true);
      }
    });

  await probe('windows-audit-routing-wide-text',['GetTrackName','GetTrackSendName','GetTrackReceiveName'],
    'Checks 300000-byte caller storage for track and routing names against C++.',async sdk=>{
      const capacity=300000;
      const [expected]=JSON.parse(await reference('probe-routing-utf8-truncation wide'));
      const buffer=await native('realloc_cmd_register_buf',[],capacity+1);
      const actual=[];
      try {
        await native('method',buffer,'WriteBytes',capacity,[91]);
        for (const [i,[api,...args]] of [['GetTrackName',track],['GetTrackSendName',track,0],['GetTrackReceiveName',target,0]].entries()) {
          const result=await sdk(api,...args,buffer,capacity);
          const bytes=await native('method',buffer,'ReadBytes',0,16);
          const [ok,...nativeBytes]=expected[i];
          const length=nativeBytes.indexOf(0)+1;
          check(ok && length>1,'native returned a terminated name');
          same([result.returnValue,...bytes.slice(0,length)],[ok,...nativeBytes.slice(0,length)],api+' native bytes and status');
          actual.push(result.out.bufOut);
        }
        same(await native('method',buffer,'ReadBytes',capacity,1),[91],'caller tail stays intact');
        return {capacity,names:actual};
      } finally { await native('realloc_cmd_clear',buffer); }
    });

  await probe('windows-audit-transport-sample-rate', ['AdvancePlaybackPosition'],
    'Compares transport state and sample counts at fractional and high sample rates.', async sdk => {
      check(reference, 'native C++ observer is required');
      const [initial, ...expected] = JSON.parse(await reference('probe-transport-sample-rate all'));
      const rates = [1000000.25,.5,2e8];
      const actual = [];
      for (let i=0; i<rates.length; ++i) {
        const frames = rates[i]<1 ? 1 : 256;
        const next = 1+frames/rates[i];
        const result = await sdk('AdvancePlaybackPosition',0,1,next,{int64:initial},rates[i],frames,0);
        const row = [result.returnValue,result.out.npos,result.out.loopcnt.int64,result.out.max_spls,result.out.sflags];
        same(row,expected[i],'native transport result at '+rates[i]);
        check(row[1]!==1 && row[3]>0,'positive transport advance');
        actual.push(row);
      }
      for (const [next,rate] of [[1,0],[1,-1],[2,1e12],[1,1e-308]]) {
        let errorCode = '';
        try { await sdk('AdvancePlaybackPosition',0,1,next,{int64:initial},rate,256,0); }
        catch (error) { errorCode=error.code; }
        same(errorCode,'INVALID_ARGUMENT','unsafe transport step rejected at '+rate);
      }
      return {rates,actual,expected};
    });

  await probe('windows-audit-transport-high-rate-loop', ['AdvancePlaybackPosition'],
    'Checks a discontinuity in an active loop with a high sample rate.', async sdk => {
      check(reference, 'native C++ observer is required');
      const {out} = await native('GetSet_LoopTimeRange2',0,false,true,0,0,false);
      const repeat = await native('GetSetRepeatEx',0,-1);
      const cursor = await native('GetCursorPositionEx',0);
      try {
        await native('GetSet_LoopTimeRange2',0,true,true,1,3,false);
        await native('GetSetRepeatEx',0,1);
        await native('SetEditCurPos',1,false,false);
        await native('OnPlayButtonEx',0);
        await until(()=>native('GetPlayStateEx',0),value=>value&1,'playing the isolated loop');
        const [initial, expected] = JSON.parse(await reference('probe-transport-sample-rate loop'));
        const rate=1000000.25, start=2.9, frames=200000;
        const result=await sdk('AdvancePlaybackPosition',0,start,start+frames/rate,{int64:initial},rate,frames,0);
        const actual=[result.returnValue,result.out.npos,result.out.loopcnt.int64,result.out.max_spls,result.out.sflags];
        same(actual,expected,'high-rate loop transport');
        if (!(expected[0]&3) || expected[3]>=frames) blocked('The host C++ call did not report a loop discontinuity: '+JSON.stringify(expected));
        return {initial,expected,actual};
      } finally {
        await native('OnStopButtonEx',0);
        await native('GetSetRepeatEx',0,repeat);
        await native('GetSet_LoopTimeRange2',0,true,true,out.startOut,out.endOut,false);
        await native('SetEditCurPos',cursor,false,false);
      }
    });

  await probe('windows-audit-armed-id-only', ['GetArmedCommand'],
    'Reads the actual armed command with and without its section-output buffer.', async sdk => {
      check(reference, 'native C++ observer is required');
      const initial = await native('GetArmedCommand',null,128);
      const observed = [];
      try {
        for (const [cmd,section] of [[40001,''],[1017,'MIDI Editor'],[0,'']]) {
          await native('ArmCommand',cmd,section);
          const expected = JSON.parse(await reference('probe-armed-id-only all'));
          same(expected,[cmd,cmd,section],'C++ armed command and section');
          const withoutSection = await sdk('GetArmedCommand',null,0);
          same([withoutSection.returnValue,withoutSection.out.secOut],[expected[1],null],'armed command ID only');
          observed.push({expected,withoutSection});
        }
      } finally {
        await native('ArmCommand',initial.returnValue,initial.out.secOut || '');
      }
      return observed;
    });

  await probe('windows-audit-empty-lice-bitmap', ['LICE_CreateBitmap','LICE__resize'],
    'Creates empty bitmaps, drops their storage and draws pixels after regrowing them.', async sdk => {
      check(reference, 'native C++ observer is required');
      const expected = JSON.parse(await reference('probe-empty-lice-bitmap all'));
      const observed = [];
      for (const mode of [0,1]) {
        const bitmap=await sdk('LICE_CreateBitmap',mode,0,0);
        check(handle(bitmap),'empty bitmap handle');
        try {
          const dimensions=async () => [await native('LICE__GetWidth',bitmap),await native('LICE__GetHeight',bitmap)];
          const actual=await dimensions();
          const resize=async (w,h) => actual.push(await sdk('LICE__resize',bitmap,w,h),...await dimensions());
          await resize(4,4);
          await native('LICE_PutPixel',bitmap,2,2,0xff304050,1,0);
          actual.push(await native('LICE_GetPixel',bitmap,2,2));
          for (const [w,h] of [[0,4],[4,0],[0,0],[0,0]]) {
            await resize(w,h);
            same(await native('LICE_GetPixel',bitmap,0,0),0,'empty bitmap contains no addressable pixels');
          }
          await resize(4,4);
          await native('LICE_PutPixel',bitmap,2,2,0xff405060,1,0);
          actual.push(await native('LICE_GetPixel',bitmap,2,2));
          same(actual,expected[mode],'SDK allocation and repeated resize');
          observed.push(actual);
        } finally {
          await native('LICE__Destroy',bitmap);
        }
      }
      return {observed,expected};
    });

  await probe('windows-audit-midi-lyrics-buffer', ['GetTrackMIDILyrics'],
    'Compares the complete lyric text and reported capacity after the SDK grows an 8-byte buffer.', async sdk => {
      check(reference, 'native C++ observer is required');
      const lyrics = Array.from({length:8}, (_, i) =>
        '1.' + (1 + i % 4) + '.' + (1 + Math.floor(i / 4)) + '\t' + String.fromCharCode(65 + i).repeat(150)
      ).join('\t') + '\t';
      check(await native('SetTrackMIDILyrics', track, 2, lyrics), 'seeded MIDI lyrics');
      const expected = JSON.parse(await reference('probe-midi-lyrics-buffer all'));
      check(expected[0] && expected[3] && expected[6] && expected[1] > 1000 && expected[7] >= expected[4],
        'C++ grew the output buffer ' + JSON.stringify(expected));
      same(expected.slice(0,3), expected.slice(3,6), 'C++ fixed and grown contents');
      const actual = await sdk('GetTrackMIDILyrics', track, 2, null, 8);
      const text = actual.out.bufOutWantNeedBig;
      let hash = 2166136261;
      for (let i=0; i<text.length; ++i) hash=Math.imul(hash ^ text.charCodeAt(i),16777619);
      same([actual.returnValue,text.length,hash>>>0,actual.out.bufOutWantNeedBig_sz],
        [expected[3],expected[4],expected[5],expected[7]], 'full lyric text and capacity');
      const buffer = await native('realloc_cmd_register_buf',[],4096);
      try {
        const fixed = await sdk('GetTrackMIDILyrics', track, 2, buffer, 4096);
        same([fixed.returnValue,fixed.out.bufOutWantNeedBig], [true,text], 'fixed document buffer remains usable');
      } finally {
        await native('realloc_cmd_clear',buffer);
      }
      const empty = await sdk('GetTrackMIDILyrics', target, 2, null, 8);
      same(empty.out.bufOutWantNeedBig,'','empty track lyrics');
      return {length:text.length, hash:hash>>>0, capacity:actual.out.bufOutWantNeedBig_sz, fixed:true, empty};
    });

  await probe('windows-audit-item-edit-output', ['GetItemEditingTime2'],
    'Compares the edit time when the source and flags outputs are omitted individually and together.', async sdk => {
      check(reference, 'native C++ observer is required');
      await native('SetEditCurPos', .625, false, false);
      const expected = JSON.parse(await reference('probe-item-edit-output idle'));
      same(expected[6], false, 'no live edit source in the idle project');
      const both = await sdk('GetItemEditingTime2', null, null);
      const noFlags = await sdk('GetItemEditingTime2', null, {omit:true});
      const noSource = await sdk('GetItemEditingTime2', {omit:true}, null);
      const neither = await sdk('GetItemEditingTime2', {omit:true}, {omit:true});
      same([both.returnValue,noFlags.returnValue,noSource.returnValue,neither.returnValue,both.out.flagsOut,noSource.out.flagsOut],
        expected.slice(0,6), 'SDK time and flags');
      same([both.out.which_itemOut,noFlags.out.flagsOut,noSource.out.which_itemOut,neither.out.which_itemOut,neither.out.flagsOut],
        [null,null,null,null,null], 'omitted pointer outputs');
      return {expected, both, noFlags, noSource, neither};
    });

  await probe('windows-audit-lice-multiply-coefficients', ['LICE_MultiplyAddRect'],
    'Checks large signed coefficients, integer boundary cases and rejection before any pixel changes.', async sdk => {
      check(reference, 'native C++ observer is required');
      const expected = JSON.parse(await reference('probe-lice-multiply-coefficients all'));
      same(expected, [0xff0aff2f,0xffffffff,0xff000000,0xffffff2f], 'native calculation and saturation controls');
      const bitmap = await native('LICE_CreateBitmap', 0, 3, 1);
      const pixel = x => native('LICE_GetPixel', bitmap, x, 0);
      try {
        await native('LICE_ClearRect', bitmap, 0, 0, 3, 1, 0, 0xffffffff);
        await native('LICE_ClearRect', bitmap, 0, 0, 1, 1, 0, 0xff027fdc);
        await sdk('LICE_MultiplyAddRect', bitmap, 0, 0, 1, 1, 2048, 0, -1500, 1, -4086, 70000, 330047, 0);
        await sdk('LICE_MultiplyAddRect', bitmap, 1, 0, 1, 1, 32768, 32768, 32768, 1, 32767, 32767, 32767, 0);
        await sdk('LICE_MultiplyAddRect', bitmap, 2, 0, 1, 1, -32768, -32768, -32768, 1, -32768, -32768, -32768, 0);
        const actual = [await pixel(0),await pixel(1),await pixel(2)];
        await sdk('LICE_MultiplyAddRect', bitmap, -100, 0, 101, 1, 65536, 1, 1, 1, 0, 0, 0, 0);
        actual.push(await pixel(0));
        same(actual, expected, 'large coefficients and edge pixels');
        for (const [scale, add] of [[32768,32768],[65536,-1],[0,8388608]]) {
          let code = '';
          try { await sdk('LICE_MultiplyAddRect', bitmap, 1, 0, 1, 1, scale, 1, 1, 1, add, 0, 0, 0); }
          catch (error) { code=error.code; }
          same(code,'INVALID_ARGUMENT','overflow rejected');
          same(await pixel(1),actual[1],'overflow leaves pixel unchanged');
        }
        await native('LICE_ClearRect', bitmap, 0, 0, 1, 1, 0, 0xff027fdc);
        let rejected = '';
        try { await sdk('LICE_MultiplyAddRect', bitmap, 0, 0, 2, 1, 65536, 1, 1, 1, 0, 0, 0, 0); }
        catch (error) { rejected=error.code; }
        same(rejected,'INVALID_ARGUMENT','unsafe second pixel rejects the whole rectangle');
        same([await pixel(0),await pixel(1)],[0xff027fdc,0xffffffff],'no partial pixel changes');
        return {actual, expected};
      } finally {
        await native('LICE__Destroy', bitmap);
      }
    });

  await probe('windows-audit-lice-multiply-system', ['LICE_MultiplyAddRect'],
    'Compares the first row of a system bitmap while keeping the other row untouched.', async sdk => {
      check(reference, 'native C++ observer is required');
      const expected = JSON.parse(await reference('probe-lice-multiply-coefficients system'));
      same(expected, [0xffff7fdc,0xffffffff], 'C++ system bitmap rows');
      const bitmap = await native('LICE_CreateBitmap', 1, 3, 2);
      try {
        await native('LICE_ClearRect', bitmap, 0, 0, 3, 2, 0, 0xffffffff);
        await native('LICE_ClearRect', bitmap, 0, 0, 1, 1, 0, 0xff027fdc);
        await sdk('LICE_MultiplyAddRect', bitmap, -100, 0, 101, 1, 65536, 1, 1, 1, 0, 0, 0, 0);
        const actual = [await native('LICE_GetPixel', bitmap, 0, 0),await native('LICE_GetPixel', bitmap, 0, 1)];
        same(actual, expected, 'system bitmap row orientation');
        return {actual, expected};
      } finally {
        await native('LICE__Destroy', bitmap);
      }
    });

  await probe('windows-audit-numeric-property-writes', [
    'SetMediaItemInfo_Value', 'SetMediaItemTakeInfo_Value', 'SetMediaTrackInfo_Value', 'SetTrackSendInfo_Value',
  ], 'Compares scalar SDK setters and their state readback for item, take, track and send.', async sdk => {
    check(reference, 'native C++ observer is required');
    const expected = JSON.parse(await reference('probe-numeric-property-writes all'));
    const cases = [
      ['MediaItem', .125, item, 'D_SNAPOFFSET'], ['MediaItemTake', .015625, take, 'F_STRETCHFADESIZE'],
      ['MediaTrack', 1, track, 'I_SPACER'], ['TrackSend', 36, track, 0, 0, 'I_MIDIFLAGS'],
    ];
    same(expected, cases.map(([, value]) => [true,value,true]), 'C++ scalar write, readback and restore');
    const actual = [];
    for (const [kind, value, ...args] of cases) {
      const get = 'Get' + kind + 'Info_Value';
      const set = 'Set' + kind + 'Info_Value';
      const original = await native(get, ...args);
      let changed, readback, restored;
      try {
        changed = await sdk(set, ...args, value);
        readback = await native(get, ...args);
      } finally {
        restored = await native(set, ...args, original) && await native(get, ...args) === original;
      }
      actual.push([changed,readback,restored]);
    }
    same(actual, expected, 'bridge scalar write, readback and restore');
    return {actual, expected};
  });

  await probe('windows-audit-take-marker-omit-name', ['GetTakeMarker'],
    'Reads the same take marker with no name buffer and checks positive and missing marker positions.', async sdk => {
      check(reference, 'native C++ observer is required');
      const color = 0x01332211;
      const index = await native('SetTakeMarker', take, -1, 'marker output fixture', .5, color);
      same(index, 0, 'seeded take marker index');
      try {
        const expected = JSON.parse(await reference('probe-take-marker-name-omission all'));
        same(expected, [.5, .5, .5, -1, color, color], 'C++ marker output');
        const colorOnly = await sdk('GetTakeMarker', take, index, null, 0, null);
        const positionOnly = await sdk('GetTakeMarker', take, index, null, 0, {omit:true});
        const missing = await sdk('GetTakeMarker', take, 1000, null, 0, {omit:true});
        same([colorOnly.returnValue, positionOnly.returnValue, missing.returnValue], expected.slice(1,4), 'marker positions');
        same([colorOnly.out.nameOut, colorOnly.out.colorOutOptional, positionOnly.out.nameOut, positionOnly.out.colorOutOptional],
          [null, color, null, null], 'optional marker outputs');
        return {expected, colorOnly, positionOnly, missing};
      } finally {
        await native('DeleteTakeMarker', take, index);
      }
    });

  await probe('windows-audit-large-lice-fill', ['LICE_SimpleFill', 'LICE_ClearRect', 'LICE_MultiplyAddRect'],
    'Compares actual pixels on a 1024-wide bitmap, including clipped, empty and null operations.', async sdk => {
      check(reference, 'native C++ observer is required');
      const expected = JSON.parse(await reference('probe-large-lice-fill all'));
      same(expected, [0xff303030, 0xff202020, 0xff303030, 0xff606060, 0xff202020, 0xff606060], 'C++ pixel controls');
      const bitmap = await native('LICE_CreateBitmap', 0, 1024, 2);
      const pixel = x => native('LICE_GetPixel', bitmap, x, 1);
      try {
        await sdk('LICE_ClearRect', bitmap, 0, 0, 1024, 2, 0, 0xff121212);
        await sdk('LICE_SimpleFill', bitmap, 768, 1, 0xff303030, 0xffffffff, 0);
        await sdk('LICE_SimpleFill', bitmap, -2147483648, 1, 0xff000000, 0, 0);
        await sdk('LICE_SimpleFill', null, 0, 0, 0, 0, 0);
        const filled = await pixel(768);
        await sdk('LICE_ClearRect', bitmap, -1000000, 0, 1000768, 2, 0, 0xff202020);
        const cleared = await pixel(767);
        const boundary = await pixel(768);
        await sdk('LICE_ClearRect', bitmap, 2147483647, 0, 1, 2, 0, 0);
        await sdk('LICE_ClearRect', bitmap, 0, 0, 0, 2, 0, 0);
        await sdk('LICE_ClearRect', null, 0, 0, 1, 1, 0, 0);
        await sdk('LICE_MultiplyAddRect', bitmap, 768, 0, 2147483647, 2, 2, 2, 2, 1, 0, 0, 0, 0);
        const adjusted = await pixel(768);
        const preserved = await pixel(767);
        await sdk('LICE_MultiplyAddRect', bitmap, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0);
        await sdk('LICE_MultiplyAddRect', null, 0, 0, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0);
        const actual = [filled, cleared, boundary, adjusted, preserved, await pixel(768)];
        same(actual, expected, 'bridge pixels match C++ output');
        return {actual, expected};
      } finally {
        await native('LICE__Destroy', bitmap);
      }
    });

  await probe('windows-audit-validate-pointers', ['ValidatePtr', 'ValidatePtr2'],
    'Compares successful, null, wrong-type and cross-tab pointer predicates with C++ SDK results.', async sdk => {
      check(reference, 'native C++ observer is required');
      const expected = JSON.parse(await reference('probe-validate-pointers all'));
      check(expected[0] && expected[3] && expected[6] && expected[7], 'native positive controls');
      const current = (await native('EnumProjects', -1, null, 0)).returnValue;
      const first = (await native('EnumProjects', 0, null, 0)).returnValue;
      const other = handle(first) === handle(current) ? (await native('EnumProjects', 1, null, 0)).returnValue : first;
      const otherTrack = await native('GetTrack', other, 0);
      const actual = [
        await sdk('ValidatePtr', track, 'MediaTrack*'),
        await sdk('ValidatePtr', null, 'MediaTrack*'),
        await sdk('ValidatePtr', track, 'MediaItem*'),
        await sdk('ValidatePtr2', current, track, 'MediaTrack*'),
        await sdk('ValidatePtr2', null, track, 'MediaTrack*'),
        await sdk('ValidatePtr2', other, track, 'MediaTrack*'),
        await sdk('ValidatePtr2', other, otherTrack, 'MediaTrack*'),
        await sdk('ValidatePtr2', current, other, 'ReaProject*'),
        await sdk('ValidatePtr2', other, null, 'MediaTrack*'),
      ];
      same(actual, expected, 'SDK pointer results');
      await native('InsertTrackInProject', 0, 2, 0);
      const removed = await native('GetTrack', 0, 2);
      await native('DeleteTrack', removed);
      same(await sdk('ValidatePtr', removed, 'MediaTrack*'), false, 'deleted track');
      same(await sdk('ValidatePtr2', 0, removed, 'MediaTrack*'), false, 'deleted track in active project');
      for (const invalid of [37, '0x1234', {handle:'invalid', extra:true}]) {
        let rejected = false;
        try { await sdk('ValidatePtr', invalid, 'MediaTrack*'); } catch { rejected = true; }
        check(rejected, 'malformed pointer argument rejected');
      }
      return {actual, expected, deleted:false};
    });

  await probe('windows-audit-numeric-pointer-properties', [
    'GetMediaTrackInfo_Value', 'GetMediaItemInfo_Value', 'GetMediaItemTakeInfo_Value', 'GetTrackSendInfo_Value',
  ], 'Checks how the four C++ numeric getters report documented pointer properties.', async sdk => {
    check(reference, 'native C++ observer is required');
    const expected = JSON.parse(await reference('probe-numeric-pointer-properties all'));
    same(expected.slice(0, 9), Array(9).fill('numeric'), 'C++ object property results');
    check(['numeric', 'zero'].includes(expected[9]), 'C++ send envelope matches the typed SDK getter ' + expected[9]);
    same(expected[10], 'zero', 'C++ unknown envelope returns zero');
    const project = (await native('EnumProjects', -1, null, 0)).returnValue;
    const source = await native('GetMediaItemTake_Source', take);
    const envelope = await native('GetTrackEnvelope', track, 0);
    const sendEnvelope = await native('GetSetTrackSendInfo', track, 0, 0, 'P_ENV:<VOLENV', null);
    check(expected[9] === 'numeric' ? handle(sendEnvelope) : sendEnvelope === null, 'send envelope kind');
    const guid = (await native('GetSetEnvelopeInfo_String', envelope, 'GUID', null, false)).out.stringNeedBig;
    const properties = [
      [project, 'GetMediaTrackInfo_Value', track, 'P_PROJECT'],
      [track, 'GetMediaItemInfo_Value', item, 'P_TRACK'],
      [track, 'GetMediaItemTakeInfo_Value', take, 'P_TRACK'],
      [item, 'GetMediaItemTakeInfo_Value', take, 'P_ITEM'],
      [source, 'GetMediaItemTakeInfo_Value', take, 'P_SOURCE'],
      [target, 'GetTrackSendInfo_Value', track, 0, 0, 'P_DESTTRACK'],
      [track, 'GetTrackSendInfo_Value', target, -1, 0, 'P_SRCTRACK'],
      [track, 'GetMediaTrackInfo_Value', target, 'P_PARTRACK'],
      [envelope, 'GetMediaTrackInfo_Value', track, 'P_ENV:' + guid],
      [sendEnvelope, 'GetTrackSendInfo_Value', track, 0, 0, 'P_ENV:<VOLENV'],
      [null, 'GetTrackSendInfo_Value', track, 0, 0, 'P_ENV:<REAWEB_MISSING_ENV'],
    ];
    for (const [object, api, ...args] of properties) {
      const actual = await sdk(api, ...args);
      check(object === null || handle(object), 'positive SDK handle');
      same(actual, object, api + ' ' + args.at(-1));
    }
    return {cpp:expected, matched:properties.map(args => [args[1], args.at(-1).replace(/\{[^}]+\}/, '{GUID}')])};
  });

  await probe('windows-audit-color', ['ColorToNative', 'ColorFromNative'],
    'Compares native RGB packing on Windows and checks distinct channels after unpacking.', async sdk => {
      const rgb = [0x18, 0x67, 0xDA];
      const color = await sdk('ColorToNative', ...rgb);
      same(color, 0xDA6718, 'Windows COLORREF');
      const {out} = await sdk('ColorFromNative', color, null, null, null);
      same([out.rOut, out.gOut, out.bOut], rgb, 'RGB channels');
      return {rgb, color};
    });

  await probe('windows-audit-tracks', [
    'InsertTrackInProject', 'GetTrack', 'GetTrackGUID', 'DeleteTrack', 'SetOnlyTrackSelected',
    'SetTrackSelected', 'GetSelectedTrack', 'GetTrackInfo',
  ], 'Adds a track, matches its GUID and index, checks selection and deletes the same track.', async sdk => {
    const count = await native('CountTracks', 0);
    await sdk('InsertTrackInProject', 0, count, 0);
    const added = await sdk('GetTrack', 0, count);
    check(handle(added) && await native('CountTracks', 0) === count + 1, 'inserted track');
    try {
      await native('GetSetMediaTrackInfo_String', added, 'P_NAME', name, true);
      const guid = await sdk('GetTrackGUID', added);
      same(guid, (await native('GetSetMediaTrackInfo_String', added, 'GUID', null, false)).out.stringNeedBig, 'track GUID');
      await sdk('SetOnlyTrackSelected', added);
      same(await native('CountSelectedTracks', 0), 1, 'exclusive selection');
      same(handle(await sdk('GetSelectedTrack', 0, 0)), handle(added), 'selected track identity');
      await sdk('SetTrackSelected', added, false);
      same(await native('CountSelectedTracks', 0), 0, 'cleared selection');
      const indexed = await sdk('GetTrackInfo', count, null);
      const object = await sdk('GetTrackInfo', added, null);
      same(indexed.returnValue, name, 'track name by index');
      same(object, indexed, 'track name and flags by handle');
      return {guid, flags: object.out.flags, count};
    } finally {
      await sdk('DeleteTrack', added);
      same(await native('CountTracks', 0), count, 'track deleted');
    }
  });

  await probe('windows-audit-mixer', [
    'CreateTrackSend', 'RemoveTrackSend', 'CSurf_OnPanChange', 'CSurf_OnPanChangeEx',
    'CSurf_OnVolumeChange', 'CSurf_OnVolumeChangeEx', 'CSurf_OnMuteChange', 'CSurf_OnMuteChangeEx',
    'CSurf_OnSoloChange', 'CSurf_OnSoloChangeEx',
  ], 'Checks track routing and reads the changed mixer fields in REAPER.', async sdk => {
    const count = await native('GetTrackNumSends', track, 0);
    const send = await sdk('CreateTrackSend', track, target);
    try {
      check(send >= 0, 'created send');
      same(await native('GetTrackNumSends', track, 0), count + 1, 'send count');
    } finally {
      if (send >= 0) check(await sdk('RemoveTrackSend', track, 0, send), 'removed send');
    }
    same(await native('GetTrackNumSends', track, 0), count, 'restored send count');
    const observed = {};
    for (const [family, property, a, b, hasRelative] of [
      ['Pan', 'D_PAN', .25, -.5, true], ['Volume', 'D_VOL', .6, .8, true],
      ['Mute', 'B_MUTE', 1, 0, false], ['Solo', 'I_SOLO', 1, 0, false],
    ]) {
      const original = await native('GetMediaTrackInfo_Value', track, property);
      try {
        for (const [suffix, command] of [['', a], ['Ex', b]]) {
          const args = [track, command];
          if (hasRelative) args.push(false);
          if (suffix) args.push(false);
          await sdk('CSurf_On' + family + 'Change' + suffix, ...args);
          const read = async () => native('GetMediaTrackInfo_Value', track, property);
          observed[property + suffix] = await until(read, value => family === 'Solo' && command
            ? value > 0 : Math.abs(value - command) < 1e-6, property + suffix);
        }
      } finally {
        await native('SetMediaTrackInfo_Value', track, property, original);
      }
    }
    return observed;
  });

  await probe('windows-audit-item', [
    'AddMediaItemToTrack', 'GetMediaItem', 'CreateNewMIDIItemInProj', 'AddTakeToMediaItem',
    'GetActiveTake', 'GetTake', 'GetMediaItemTake', 'GetMediaItemTakeByGUID', 'GetMediaItemTake_Item',
    'GetMediaItemTake_Track', 'SetActiveTake', 'SetMediaItemLength', 'SetMediaItemPosition',
    'SetMediaItemSelected', 'SelectAllMediaItems', 'GetSelectedMediaItem', 'DeleteTrackMediaItem',
  ], 'Checks item/take identity, geometry, selection and deletion. MIDI creation covers both seconds and QN.', async sdk => {
    const count = await native('CountMediaItems', 0);
    const empty = await sdk('AddMediaItemToTrack', target);
    const media = await sdk('CreateNewMIDIItemInProj', target, 10, 12, false);
    const byBeats = await sdk('CreateNewMIDIItemInProj', target, 16, 20, true);
    try {
      const items = [];
      for (let i = 0; i < count + 3; i++) items.push(handle(await sdk('GetMediaItem', 0, i)));
      check([empty, media, byBeats].every(value => items.includes(handle(value))), 'items present in project');
      const beatsTime = await native('TimeMap2_QNToTime', 0, 16);
      near(await native('GetMediaItemInfo_Value', byBeats, 'D_POSITION'), beatsTime, 'beat-based item');
      near(await native('GetMediaItemInfo_Value', media, 'D_POSITION'), 10, 'seconds-based item');
      const first = await sdk('GetActiveTake', media);
      check(await native('TakeIsMIDI', first), 'default MIDI take');
      const extra = await sdk('AddTakeToMediaItem', media);
      same(handle(await sdk('GetTake', media, 0)), handle(first), 'first take');
      same(handle(await sdk('GetMediaItemTake', media, 1)), handle(extra), 'second take');
      const guid = (await native('GetSetMediaItemTakeInfo_String', extra, 'GUID', null, false)).out.stringNeedBig;
      same(handle(await sdk('GetMediaItemTakeByGUID', 0, guid)), handle(extra), 'take found by GUID');
      same(handle(await sdk('GetMediaItemTake_Item', extra)), handle(media), 'parent item');
      same(handle(await sdk('GetMediaItemTake_Track', extra)), handle(target), 'parent track');
      await sdk('SetActiveTake', extra);
      same(handle(await sdk('GetActiveTake', media)), handle(extra), 'activated second take');
      check(await sdk('SetMediaItemPosition', empty, 15, false), 'move item');
      check(await sdk('SetMediaItemLength', empty, 2.5, false), 'resize item');
      near(await native('GetMediaItemInfo_Value', empty, 'D_POSITION'), 15, 'saved position');
      near(await native('GetMediaItemInfo_Value', empty, 'D_LENGTH'), 2.5, 'saved length');
      await sdk('SelectAllMediaItems', 0, false);
      same(await native('CountSelectedMediaItems', 0), 0, 'cleared selection');
      await sdk('SetMediaItemSelected', empty, true);
      same(handle(await sdk('GetSelectedMediaItem', 0, 0)), handle(empty), 'selected item');
      return {count, beatsTime, guid, length: 2.5};
    } finally {
      for (const value of [byBeats, media, empty]) check(await sdk('DeleteTrackMediaItem', target, value), 'remove fixture item');
      same(await native('CountMediaItems', 0), count, 'restored item count');
    }
  });

  await probe('windows-audit-take-marker', ['SetTakeMarker', 'GetTakeMarkerInfo', 'SetTakeMarkerInfo', 'DeleteTakeMarker'],
    'Creates an actual take marker, adjusts its documented LENGTH attribute and verifies deletion.', async sdk => {
      const before = await native('GetNumTakeMarkers', take);
      const index = await sdk('SetTakeMarker', take, -1, name, .25, 0);
      check(index >= 0, 'created take marker');
      try {
        const mark = await native('GetTakeMarker', take, index, null, 256, null);
        near(mark.returnValue, .25, 'source time');
        same(mark.out.nameOut, name, 'marker name');
        check(await sdk('SetTakeMarkerInfo', take, index, 'LENGTH', .125), 'write take marker length');
        near(await sdk('GetTakeMarkerInfo', take, index, 'LENGTH'), .125, 'stored marker length');
        return {index, length: .125};
      } finally {
        check(await sdk('DeleteTakeMarker', take, index), 'remove take marker');
        same(await native('GetNumTakeMarkers', take), before, 'restored marker count');
      }
    });

  for(const [api,mode] of [['MIDI_InsertNote','insert'],['MIDI_SetCC','cc'],
    ['MIDI_SetCCShape','shape'],['MIDI_SetNote','note']])
    await probe('windows-audit-evidence-midi-optionals-'+mode,[api],
      'Compares actual packed MIDI bytes after native updates with independent optional fields and sort modes.',async sdk=>{
        const ref=async(kind,mask,sort)=>(await reference('probe-audit-midi-optionals '+[kind,mask,sort].join(' ')))
          .trim().split(/\s+/).map(Number);
        const saved=await native('MIDI_GetAllEvts',take,null,16384);
        check(saved.returnValue,'original MIDI state');
        const events=[[120,0x90,60,90],[20,0xb0,7,64],[20,0x90,62,84],[60,0xb0,10,45],
          [20,0x80,60,0],[60,0x80,62,0],[660,0xb0,123,0]];
        const seed=new Uint8Array(events.length*12);
        const header=new DataView(seed.buffer);
        events.forEach(([offset,...packet],index)=>{
          header.setInt32(index*12,offset,true);
          header.setInt32(index*12+5,packet.length,true);
          seed.set(packet,index*12+9);
        });
        const baseline=Array.from(seed);
        const reset=async()=>check(await native('MIDI_SetAllEvts',take,baseline,baseline.length),'reset MIDI fixture');
        const params=mode==='note'?[true,true,180,275,3,66,101]:[true,true,270,224,3,11,96];
        const masks=mode==='shape'?[0,1,2,3,4,5]:mode==='insert'?[0]:[0,1,2,4,8,16,32,64,127];
        const scopes=masks.map(mask=>[mask,-1]);
        for(const sort of [0,1]) scopes.push([masks.at(-1),sort]);
        let changed=0;
        try {
          await reset();
          const initial=(await ref('read',0,-1)).slice(1);
          check(initial.length===2 && initial[0]>0,'native MIDI seed');
          for(const [mask,sort] of scopes) {
            const flag=sort<0?null:Boolean(sort);
            await reset();
            const expected=await ref(mode,mask,sort);
            same(expected[0],1,'C++ reports a successful '+mode+' / '+mask+' / '+sort);
            await reset();
            let result;
            if(mode==='insert') {
              check(await sdk(api,take,true,true,330,400,3,66,101,flag),'first inserted note');
              result=await sdk(api,take,false,false,180,225,3,67,88,flag);
            } else if(mode==='shape') {
              result=await sdk(api,take,0,mask,.375,flag);
            } else {
              result=await sdk(api,take,0,...params.map((value,index)=>mask & (1<<index)?value:null),flag);
            }
            same([+result,...(await ref('read',0,-1)).slice(1)],expected,'actual native MIDI bytes for '+mode+' / '+mask+' / '+sort);
            if(expected[2]!==initial[1]) ++changed;
            if(flag) await native('MIDI_Sort',take);
          }
          check(changed>0,'the calls changed actual MIDI events');
          return {mode,combinations:scopes.length,changed};
        } finally {
          check(await native('MIDI_SetAllEvts',take,saved.out.bufOutNeedBig,saved.out.bufOutNeedBig_sz),'restore MIDI');
        }
      });

  await probe('windows-audit-evidence-midi-note-negative',['MIDI_SetNote'],
    'Checks negative numeric sentinels preserve existing note properties while boolean changes still apply.',async sdk=>{
      const saved=await native('MIDI_GetAllEvts',take,null,16384);
      check(saved.returnValue,'original MIDI state');
      const read=async()=>(await native('MIDI_GetNote',take,0,null,null,null,null,null,null,null)).out;
      try {
        check(await native('MIDI_InsertNote',take,false,false,1,2,0,60,90,false),'control note');
        const before=await read();
        check(before.startppqposOut>=0 && before.endppqposOut>=0,'real control note');
        check(await sdk('MIDI_SetNote',take,0,true,null,-1,-1,-1,-1,-1,null),'negative optional values');
        same(await read(),{...before,selectedOut:true},'negative values leave every numeric property unchanged');
        return {preserved:true,selected:true};
      } finally {
        await native('MIDI_SetAllEvts',take,saved.out.bufOutNeedBig,saved.out.bufOutNeedBig_sz);
      }
    });

  await probe('windows-audit-midi', [
    'MIDI_InsertNote', 'MIDI_InsertCC', 'MIDI_SetNote', 'MIDI_SetCC', 'MIDI_SetCCShape',
    'MIDI_Sort', 'MIDI_SelectAll', 'MIDI_DeleteNote', 'MIDI_DeleteCC', 'MIDI_DeleteTextSysexEvt',
  ], 'Checks changed note, CC, Bézier tension and text event data before deletion.', async sdk => {
      const media = await native('CreateNewMIDIItemInProj', target, 10, 12, null);
      const edit = await native('GetActiveTake', media);
      try {
        check(await sdk('MIDI_InsertNote', edit, false, false, 300, 400, 0, 63, 90, true), 'insert late note');
        check(await sdk('MIDI_InsertNote', edit, false, false, 100, 200, 1, 62, 80, true), 'insert early note');
        check(await sdk('MIDI_InsertCC', edit, false, false, 160, 0xB0, 1, 11, 20), 'insert CC');
        await sdk('MIDI_Sort', edit);
        const readNote = async () => (await native('MIDI_GetNote', edit, 0, null, null, null, null, null, null, null)).out;
        near((await readNote()).startppqposOut, 100, 'sorted early note');
        check(await sdk('MIDI_SetNote', edit, 0, null, null, null, null, null, 67, 95, false), 'update note');
        const note = await readNote();
        same([note.chanOut, note.pitchOut, note.velOut], [1, 67, 95], 'note fields');
        check(await sdk('MIDI_SetCC', edit, 0, null, null, null, null, null, null, 77, false), 'update CC');
        const cc = (await native('MIDI_GetCC', edit, 0, null, null, null, null, null, null, null)).out;
        same([cc.chanOut, cc.msg2Out, cc.msg3Out], [1, 11, 77], 'CC fields');
        check(await sdk('MIDI_SetCCShape', edit, 0, 5, .33, false), 'set Bézier shape');
        const shape = (await native('MIDI_GetCCShape', edit, 0, null, null)).out;
        same(shape.shapeOut, 5, 'CC shape');
        near(shape.beztensionOut, .33, 'CC tension', 1e-5);
        await sdk('MIDI_SelectAll', edit, true);
        check((await readNote()).selectedOut, 'select all notes');
        await sdk('MIDI_SelectAll', edit, false);
        check(!(await readNote()).selectedOut, 'clear note selection');
        check(await native('MIDI_InsertTextSysexEvt', edit, false, false, 120, 1, [65, 66], 2), 'insert text event');
        check(await sdk('MIDI_DeleteTextSysexEvt', edit, 0), 'delete text event');
        check(await sdk('MIDI_DeleteCC', edit, 0), 'delete CC');
        check(await sdk('MIDI_DeleteNote', edit, 0), 'delete note');
        const count = (await native('MIDI_CountEvts', edit, null, null, null)).out;
        same([count.notecntOut, count.ccevtcntOut, count.textsyxevtcntOut], [1, 0, 0], 'event counts');
        return {pitch: note.pitchOut, cc: cc.msg3Out, shape: shape.shapeOut, count};
      } finally { await native('DeleteTrackMediaItem', target, media); }
    });

  await probe('windows-audit-ext-state', ['SetExtState', 'GetExtState', 'DeleteExtState'],
    'Writes Unicode state with persist on and off, checks both values and observes deletion.', async sdk => {
      const key = 'native-windows-audit';
      for (const persist of [false, true]) {
        try {
          await sdk('SetExtState', name, key, '测试 🎵', persist);
          same(await sdk('GetExtState', name, key), '测试 🎵', 'Unicode value');
        } finally { await sdk('DeleteExtState', name, key, persist); }
        same(await sdk('GetExtState', name, key), '', 'empty after deletion');
      }
      return {persistentAndVolatile: true, deleted: true};
    });

  await probe('windows-audit-transport', ['GetPlayState', 'OnPlayButton', 'OnStopButton', 'GetPlayLoopCnt'],
    'Observes playback start and stop and verifies the signed 64-bit host loop counters.', async sdk => {
      await native('OnStopButton');
      same(await sdk('GetPlayState'), 0, 'stopped');
      try {
        await sdk('OnPlayButton');
        const playing = await until(() => sdk('GetPlayState'), flags => (flags & 1) === 1, 'playing');
        const loop = await sdk('GetPlayLoopCnt', 0, null);
        check([loop.returnValue, loop.out.render_skip_loopcnt].every(value => /^-?\d+$/.test(value.int64)), '64-bit loop counters');
        await sdk('OnStopButton');
        await until(() => sdk('GetPlayState'), flags => flags === 0, 'stopped again');
        return {playing, loop};
      } finally { await native('OnStopButton'); }
    });

  await probe('windows-audit-view', ['GetSet_ArrangeView2', 'GetMainHwnd', 'DockIsChildOfDock'],
    'Round-trips arrange view bounds and checks the top-level host window.', async sdk => {
      const hwnd = await sdk('GetMainHwnd');
      check(handle(hwnd) && handle(hwnd) === handle(await native('GetMainHwnd')), 'main HWND identity');
      const dock = await sdk('DockIsChildOfDock', hwnd, null);
      check(dock.returnValue < 0 && dock.out.isFloatingDockerOut === false, 'main window is not a dock child');
      const getView = async () => (await sdk('GetSet_ArrangeView2', 0, false, 0, 0, 0, 0)).out;
      const before = await getView();
      try {
        await sdk('GetSet_ArrangeView2', 0, true, 0, 0, 2, 8);
        const moved = await getView();
        near(moved.start_timeInOut, 2, 'arrange start', .03);
        near(moved.end_timeInOut, 8, 'arrange end', .03);
        return {moved, dockIndex: dock.returnValue};
      } finally {
        await native('GetSet_ArrangeView2', 0, true, 0, 0, before.start_timeInOut, before.end_timeInOut);
      }
    });

  await probe('windows-audit-cursor', ['SetCursorContext'],
    'Changes REAPER focus between tracks, items and a selected envelope, then clears the envelope selection.', async sdk => {
      const envelope = await native('GetFXEnvelope', track, 0, 0, true);
      check(handle(envelope), 'fixture envelope');
      try {
        await native('SetMediaItemSelected', item, true);
        await sdk('SetCursorContext', 1, null);
        same(await native('GetCursorContext2', true), 1, 'item context');
        await sdk('SetCursorContext', 0, null);
        same(await native('GetCursorContext2', true), 0, 'track context');
        await sdk('SetCursorContext', 2, envelope);
        same(handle(await native('GetSelectedEnvelope', 0)), handle(envelope), 'selected envelope identity');
        await sdk('SetCursorContext', 2, null);
        same(await native('GetSelectedEnvelope', 0), null, 'cleared envelope context');
        return {item: 1, track: 0, selectedEnvelope: true, cleared: true};
      } finally { await native('SetCursorContext', 1, null); }
    });

  await probe('windows-audit-optional-stretch', ['GetTakeStretchMarker'],
    'Reads a real stretch marker with a source-position pointer and with that pointer explicitly omitted.', async sdk => {
      const audio = await audioTake(target);
      try {
        const index = await native('SetTakeStretchMarker', audio.take, -1, .125, .1875);
        check(index >= 0, 'insert stretch marker');
        const full = await sdk('GetTakeStretchMarker', audio.take, index, null, null);
        const omitted = await sdk('GetTakeStretchMarker', audio.take, index, null, {omit:true});
        same([full.returnValue, omitted.returnValue], [index,index], 'marker index');
        near(full.out.posOut, .125, 'item position');
        near(full.out.srcposOutOptional, .1875, 'source position');
        same(omitted.out, {posOut:.125,srcposOutOptional:null}, 'omitted source position');
        return {full, omitted};
      } finally { await native('DeleteTrackMediaItem', target, audio.item); }
    });

  await probe('windows-audit-bitmap', ['LICE_Clear', 'LICE_Copy', 'LICE__Destroy'],
    'Checks every pixel after clearing and copying, then verifies the destroyed bitmap cannot be accessed.', async sdk => {
      const source = await native('LICE_CreateBitmap', 0, 4, 3);
      const dest = await native('LICE_CreateBitmap', 0, 4, 3);
      try {
        const color = 0xFFA1306A;
        await sdk('LICE_Clear', source, color);
        await sdk('LICE_Clear', dest, 0);
        const pixels = async bitmap => (await native('LICE__GetBits', bitmap)).pixels;
        same(await pixels(dest), Array(12).fill(0), 'cleared destination');
        await sdk('LICE_Copy', dest, source);
        same(await pixels(dest), Array(12).fill(color), 'copied exact pixels');
        await sdk('LICE__Destroy', dest);
        const released = await native('LICE__GetWidth', dest).then(() => null, error => error.code);
        same(released, 'INVALID_HANDLE', 'bitmap handle released');
        return {pixels:12, released};
      } finally { await native('LICE__Destroy', source); }
    });

  await probe('windows-audit-marker-delete', ['DeleteProjectMarkerByIndex'],
    'Deletes a marker and a region by their enumeration index and verifies the remaining entry.', async sdk => {
      const marker = await native('AddProjectMarker2', 0, false, 20, 0, name, 71, 0);
      const region = await native('AddProjectMarker2', 0, true, 21, 23, name, 72, 0);
      const locate = async id => {
        const count = (await native('CountProjectMarkers', 0, null, null)).returnValue;
        for (let i = 0; i < count; i++) {
          const entry = await native('EnumProjectMarkers3', 0, i, null, null, null, null, null, null);
          if (entry.out.markrgnindexnumberOut === id) return i;
        }
        return -1;
      };
      try {
        for (const id of [region, marker]) {
          const index = await locate(id);
          check(index >= 0 && await sdk('DeleteProjectMarkerByIndex', 0, index), 'delete by enumeration index');
          same(await locate(id), -1, 'deleted project entry');
        }
        return {marker, region};
      } finally {
        if (await locate(marker) >= 0) await native('DeleteProjectMarker', 0, marker, false);
        if (await locate(region) >= 0) await native('DeleteProjectMarker', 0, region, true);
      }
    });

  await probe('windows-audit-envelope-sort', ['Envelope_SortPoints', 'Envelope_SortPointsEx'],
    'Appends out-of-order points with noSort enabled, then checks their actual order after each sort.', async sdk => {
      const envelope = await native('GetFXEnvelope', track, 0, 0, true);
      const time = async index => (await native('GetEnvelopePoint', envelope, index, null, null, null, null, null)).out.timeOut;
      const count = await native('CountEnvelopePoints', envelope);
      for (const [method, extra] of [['Envelope_SortPoints', []], ['Envelope_SortPointsEx', [-1]]]) {
        try {
          check(await native('InsertEnvelopePoint', envelope, 31, .6, 0, 0, false, true), 'insert later point');
          check(await native('InsertEnvelopePoint', envelope, 30, .4, 0, 0, false, true), 'insert earlier point');
          same([await time(count), await time(count + 1)], [31, 30], 'points before sort');
          check(await sdk(method, envelope, ...extra), 'sort envelope');
          same([await time(count), await time(count + 1)], [30, 31], 'points after sort');
        } finally { await native('DeleteEnvelopePointRange', envelope, 29, 32); }
      }
      return {before:[31,30],after:[30,31]};
    });

  await probe('windows-audit-actions', ['SectionFromUniqueID', 'Main_OnCommand', 'Main_OnCommandEx'],
    'Resolves the real Main and MIDI sections, then checks both action dispatch forms against REAPER selection.', async sdk => {
      const main = await sdk('SectionFromUniqueID', 0);
      const midi = await sdk('SectionFromUniqueID', 32060);
      check(handle(main) && handle(midi) && handle(main) !== handle(midi), 'distinct action sections');
      await native('SetOnlyTrackSelected', track);
      const count = await native('CountTracks', 0);
      await sdk('Main_OnCommand', 40296, 0);
      same(await native('CountSelectedTracks', 0), count, 'all tracks selected by action');
      await sdk('Main_OnCommandEx', 40297, 0, 0);
      same(await native('CountSelectedTracks', 0), 0, 'all tracks deselected by action');
      await native('SetOnlyTrackSelected', track);
      return {selected:count, unselected:0};
    });

  await probe('windows-audit-take-fx', ['TakeFX_AddByName'],
    'Checks existing lookup, forced creation and indexed insertion on a real take FX chain.', async sdk => {
      const fx = 'SDKFocus/tone.jsfx';
      const count = await native('TakeFX_GetCount', take);
      const known = await sdk('TakeFX_AddByName', take, fx, 0);
      check(known >= 0 && await native('TakeFX_GetCount', take) === count, 'lookup without insertion');
      const created = await sdk('TakeFX_AddByName', take, fx, -1000);
      check(created === 0 && await native('TakeFX_GetCount', take) === count + 1, 'insert at index zero');
      try {
        const title = await native('TakeFX_GetFXName', take, 0, null, 256);
        check(title.returnValue && /SDK/i.test(title.out.bufOut), 'inserted SDK test FX');
        return {known, created};
      } finally { check(await native('TakeFX_Delete', take, created), 'remove inserted FX'); }
    });

  await probe('windows-audit-resources', ['PCM_Source_Destroy', 'LICE_CreateFont', 'LICE__DestroyFont', 'PCM_Sink_Enum'],
    'Checks the native encoder list and verifies resource handles are invalidated after destruction.', async sdk => {
      const encoder = await sdk('PCM_Sink_Enum', 0, null);
      check(encoder.returnValue > 0 && /\w/.test(encoder.out.descstrOut), 'valid encoder descriptor');
      const source = await native('PCM_Source_CreateFromType', 'MIDI');
      check(handle(source), 'owned MIDI source');
      await sdk('PCM_Source_Destroy', source);
      const destroyed = await native('GetMediaSourceType', source, null, 64).then(() => null, error => error.code);
      same(destroyed, 'INVALID_HANDLE', 'source handle invalidated');
      const font = await sdk('LICE_CreateFont');
      check(handle(font), 'owned font');
      await sdk('LICE__DestroyFont', font);
      const fontReleased = await native('LICE__DestroyFont', font).then(() => null, error => error.code);
      same(fontReleased, 'INVALID_HANDLE', 'font handle invalidated');
      return {encoder: encoder.returnValue, description: encoder.out.descstrOut};
    });

  await probe('windows-audit-latency', ['GetInputOutputLatency', 'GetOutputLatency'],
    'Compares device sample latencies and output seconds with a direct C++ SDK read on the same active driver.', async sdk => {
      if (!reference) blocked('Requires the C++ latency observer.');
      await native('OnPlayButton');
      try {
        await until(() => native('Audio_IsRunning'), Boolean, 'isolated audio driver startup');
        const [inputSamples, outputSamples, outputSeconds] = (await reference('probe-audio-latency')).trim().split(/\s+/).map(Number);
        check(Number.isFinite(inputSamples) && outputSamples > 0 && outputSeconds > 0, 'positive native output latency');
        const {out} = await sdk('GetInputOutputLatency', null, null);
        same([out.inputlatencyOut, out.outputLatencyOut], [inputSamples, outputSamples], 'sample latency');
        near(await sdk('GetOutputLatency'), outputSeconds, 'output latency in seconds');
        return {inputSamples, outputSamples, outputSeconds};
      } finally { await native('OnStopButton'); }
    });

  await probe('windows-audit-take-fx-envelope-name', ['GetTakeEnvelopeByName'],
    'Compares lookup by the real take FX parameter envelope label with a direct C++ SDK call.', async sdk => {
      if (!reference) blocked('Requires the C++ envelope observer.');
      const fxEnvelope = await native('TakeFX_GetEnvelope', take, 0, 0, true);
      check(handle(fxEnvelope), 'actual take FX envelope by parameter');
      const label = (await native('GetEnvelopeName', fxEnvelope, null, 256)).out.bufOut;
      check(typeof label === 'string' && label.length > 0, 'actual envelope label');
      const expected = Number(await reference('probe-take-fx-envelope'));
      check(expected === 0 || expected === 1, 'C++ lookup should find the same envelope or return null');
      const found = await sdk('GetTakeEnvelopeByName', take, label);
      same(handle(found), expected ? handle(fxEnvelope) : undefined, 'result matches the C++ lookup');
      return {label, cppFound:Boolean(expected), bridgeFound:Boolean(found)};
    });

  await probe('windows-audit-named-fx-config', ['TrackFX_SetNamedConfigParm', 'TakeFX_SetNamedConfigParm'],
    'Uses REAPER’s actual FX chains to write and independently read changed instance names.', async (sdk, mode) => {
      for (const [family, owner] of [['TrackFX',track], ['TakeFX',take]]) {
        const property = 'renamed_name';
        const read = async () => (await native(family+'_GetNamedConfigParm',owner,0,property,null,256)).out.bufOutNeedBig;
        const initial = await read() ?? '';
        const name = 'SDK 332 '+family+' '+mode;
        try {
          same(await sdk(family+'_SetNamedConfigParm',owner,0,property,name), true, 'host setter returns');
          same(await read(), name, 'renamed instance');
        } finally { await native(family+'_SetNamedConfigParm',owner,0,property,initial); }
      }
      return {track:true,take:true};
    });

  await probe('windows-audit-paths', ['file_exists', 'EnumerateFiles', 'EnumerateSubdirectories'],
    'Checks readable and missing files, the enumeration sentinel and SDK directory-cache invalidation.', async (sdk, mode) => {
      const folder = directory+'/sdk-332';
      const list = async name => {
        await sdk(name, folder, -1);
        const entries = [];
        for (let i=0; i<20; i++) {
          const entry = await sdk(name, folder, i);
          if (entry === null) return entries.sort();
          entries.push(entry);
        }
        throw Error('SDK did not terminate directory enumeration');
      };
      same(await sdk('file_exists',folder+'/entry.txt'),true,'readable entry');
      same(await sdk('file_exists',folder+'/does-not-exist'),false,'missing entry');
      const before = await list('EnumerateFiles');
      for (const fixture of ['entry.txt','probe.mid','probe.png','probe.wav'])
        check(before.includes(fixture),'missing SDK file '+fixture);
      const added = 'new-'+mode+'.txt';
      await reaper.fs.writeText('sdk-332/'+added, 'directory enumeration', {overwrite:true});
      const after = await list('EnumerateFiles');
      same(after,before.concat(added).sort(),'cache invalidation');
      const directories = await list('EnumerateSubdirectories');
      check(directories.includes('nested') && !directories.includes('entry.txt'),'subdirectory result');
      return {files:after,directories};
    });

  await probe('windows-audit-png', ['LICE_LoadPNG'],
    'Loads an actual PNG into a new or reused managed bitmap and reads the exact resulting pixel.', async sdk => {
      const path = directory+'/sdk-332/probe.png';
      const created = await sdk('LICE_LoadPNG',path,null);
      check(handle(created), 'decoded PNG handle');
      try {
        const pixel = await native('LICE__GetBits',created);
        same([pixel.width,pixel.height,pixel.pixels],[1,1,[0xffff0000]],'decoded RGB pixel');
        await native('LICE_Clear',created,0);
        const reused = await sdk('LICE_LoadPNG',path,created);
        same(handle(reused),handle(created),'reused bitmap');
        same((await native('LICE__GetBits',reused)).pixels,[0xffff0000],'rewritten RGB pixel');
        same(await sdk('LICE_LoadPNG',directory+'/sdk-332/missing.png',null),null,'missing PNG');
        return {pixels:pixel.pixels,reused:true};
      } finally { await native('LICE__Destroy',created); }
    });

  await probe('windows-audit-media-reader', ['PCM_Source_CreateFromFileEx'],
    'Checks both import flags against a real WAV and verifies the forced MIDI decoder and its backing path.', async sdk => {
      for (const forced of [false,true]) {
        const src = await sdk('PCM_Source_CreateFromFileEx',directory+'/sdk-332/probe.wav',forced);
        check(handle(src),'opened real WAV');
        try {
          same(await native('GetMediaSourceSampleRate',src),48000,'WAV sample rate');
          near((await native('GetMediaSourceLength',src,null)).returnValue,.5,'WAV duration');
        } finally { await native('PCM_Source_Destroy',src); }
      }
      const src = await sdk('PCM_Source_CreateFromFileEx',directory+'/sdk-332/probe.mid',true);
      check(handle(src),'opened file-backed MIDI');
      try {
        same((await native('GetMediaSourceType',src,null,64)).out.typebufOut,'MIDI','MIDI decoder type');
        const filename = (await native('GetMediaSourceFileName',src,null,2048)).out.filenamebufOut;
        check(filename?.replaceAll('\\','/').endsWith('/sdk-332/probe.mid'),'actual MIDI decoder filename '+filename);
        return {wavFlags:[false,true],midiPathPreserved:true};
      } finally { await native('PCM_Source_Destroy',src); }
    });

  await probe('windows-audit-midi-sort-lease', ['MIDI_DisableSort'],
    'Checks actual insertion order while sorting is disabled and the resulting order after explicit MIDI_Sort.', async sdk => {
      const clip = await native('CreateNewMIDIItemInProj',target,10,12,null);
      const edit = await native('GetActiveTake',clip);
      const firstTick = async () => (await native('MIDI_GetNote',edit,0,null,null,null,null,null,null,null)).out.startppqposOut;
      try {
        await sdk('MIDI_DisableSort',edit);
        for (const tick of [300,100]) check(await native('MIDI_InsertNote',edit,false,false,tick,tick+60,0,64,95,null),'insert fixture note');
        same(await firstTick(),300,'disabled sort preserves insertion order');
        await native('MIDI_Sort',edit);
        same(await firstTick(),100,'explicit sort observed');
        return {disabledOrder:[300,100],sortedOrder:[100,300]};
      } finally {
        await native('MIDI_Sort',edit);
        await native('DeleteTrackMediaItem',target,clip);
      }
    });

  await probe('windows-audit-message-modes', ['MB', 'ShowMessageBox'],
    'Checks native button return codes across the documented message box modes.', async sdk => {
      if (!messageCases) blocked('Requires the Windows native dialog fixture.');
      const results = {};
      for (const [api, type, reply, title] of messageCases) {
        const result = await sdk(api,'Isolated SDK message',title,type);
        same(result,reply,api+' button result for type '+type);
        (results[api] ??= {})[type] = result;
      }
      return results;
    });

  await probe('windows-audit-input-dialog', ['GetUserInputs'],
    'Verifies 16 fields, acceptance and cancellation with caller storage above 256 KiB.', async sdk => {
      if (!inputDialogTitle) blocked('Requires the Windows native dialog fixture.');
      const fields = Array.from({length:16},(_,index)=>'Field '+(index+1));
      const values = fields.map((_,index)=>String(index+1)).join('|');
      const captions = [...fields,'separator=|'].join(',');
      const capacity=300000;
      const buffer=await native('realloc_cmd_register_buf',[...bytesFor(values),0],capacity);
      try {
        const accepted=await sdk('GetUserInputs',inputDialogTitle,16,captions,buffer,capacity);
        same([accepted.returnValue,accepted.out.retvals_csv],[true,values],'accepted input values');
        const cancelled=await sdk('GetUserInputs',inputDialogTitle,16,captions,buffer,capacity);
        same(cancelled.returnValue,false,'cancelled input dialog');
        return {fields:16,values,capacity,cancelled:true};
      } finally { await native('realloc_cmd_clear',buffer); }
    });

  await probe('windows-audit-load-save-context', ['GetCurrentProjectInLoadSave'],
    'Compares queued calls made outside save with a direct SDK query from a real project-config callback.', async (sdk,mode) => {
      if (!reference) blocked('Requires the native project-config observer.');
      same(await sdk('GetCurrentProjectInLoadSave'),null,'no active save before');
      await reaper.fs.writeText('sdk-332-context.txt',mode,{overwrite:true});
      await native('Main_SaveProjectEx',0,directory+'/sdk-332-context-'+mode+'.rpp',8);
      const saved = await until(
        () => reaper.fs.readText('sdk-332-context-observed.txt').then(text=>text.trim(),()=>null),
        text => text?.startsWith(mode+' '), 'real project save callback');
      same(saved,mode+' 1','direct SDK returned a project during save');
      same(await sdk('GetCurrentProjectInLoadSave'),null,'no active save after');
      return {outsideSave:null,nativeSaveCallbackProject:true};
    });

  await probe('windows-audit-force-save-as', ['Main_SaveProject'],
    'Checks the actual project file written by the SDK force-Save-As flag.', async (sdk,mode) => {
      const title = 'SDK 332 Save As '+mode;
      await native('GetSetMediaTrackInfo_String',track,'P_NAME',title,true);
      await native('MarkProjectDirty',0);
      await sdk('Main_SaveProject',0,true);
      const file = 'sdk-332-save-'+mode+'.rpp';
      const content = await reaper.fs.readText(file);
      check(content.startsWith('<REAPER_PROJECT') && content.includes(title),'saved project contains updated track');
      return {file,title};
    });

  for (const prefix of ['plain','noprompt','template','fxoffline']) {
    await probe('windows-audit-open-project-'+prefix, ['Main_openProject'],
      'Reopens a real RPP using the SDK '+prefix+' prefix and verifies the loaded project state.', async (sdk,mode) => {
        const stem = 'sdk-299-'+prefix+'-'+mode;
        const file = directory+'/'+stem+'.rpp';
        const base = stem+'-base.rpp';
        const setName = (owner,value) => native('GetSetMediaTrackInfo_String',owner,'P_NAME',value,true);
        const current = await native('GetTrack',0,0);
        const title = 'SDK 299 '+prefix+' '+mode;
        await setName(current,'SDK 299 original track');
        await native('Main_SaveProjectEx',0,directory+'/'+base,8);
        const project = await reaper.fs.readText(base);
        check(project.includes('SDK 299 original track'),'baseline RPP track');
        await reaper.fs.writeText(stem+'.rpp',project.replace('SDK 299 original track',title));
        if (prefix==='noprompt') await setName(current,'Unsaved edit');
        await sdk('Main_openProject',prefix==='plain' ? file : prefix+':'+file);
        const old = await native('GetTrackGUID',current).then(()=>null,error=>error.code);
        same(old,'INVALID_HANDLE','prior project handle was invalidated');
        const loaded = await native('GetTrack',0,0);
        const name = (await native('GetTrackName',loaded,null,256)).out.bufOut;
        same(name,title,'loaded track name');
        if (prefix==='fxoffline') {
          check(await native('TrackFX_GetCount',loaded)>0,'reopened track has the seeded FX');
          same(await native('TrackFX_GetOffline',loaded,0),true,'native FX loaded offline');
        }
        return {prefix,name,offline:prefix==='fxoffline'};
      });
  }

  await probe('windows-audit-subproject-source', ['GetSubProjectFromSource'],
    'Resolves the project linked to a real subproject item inserted by REAPER before opening the page.', async (sdk,mode) => {
      const [inserted,trackCount] = (await reaper.fs.readText('sdk-subproject-insert.txt')).trim().split(' ').map(Number);
      if (inserted<1) blocked('REAPER did not insert the saved RPP as a subproject media item.');
      let source, sourceIndex;
      const observed = [];
      for (let index=0, count=await native('CountMediaItems',0); index<count; index++) {
        const media = await native('GetMediaItem',0,index);
        const take = await native('GetActiveTake',media);
        if (!take) continue;
        const candidate = await native('GetMediaItemTake_Source',take);
        const file = (await native('GetMediaSourceFileName',candidate,null,4096)).out.filenamebufOut;
        const type = (await native('GetMediaSourceType',candidate,null,128)).out.typebufOut;
        observed.push({index,type,file:file?.split(/[\\/]/).at(-1)});
        if (/sdk-299-child\.rpp(?:-PROX)?$/i.test(file)) {
          source = candidate;
          sourceIndex = index;
          break;
        }
      }
      if (!source) blocked('The inserted subproject item is absent. Sources: '+JSON.stringify(observed));
      const type = (await native('GetMediaSourceType',source,null,128)).out.typebufOut;
      const referenceName = reference ? await reference('probe-subproject '+sourceIndex) : null;
      const project = await sdk('GetSubProjectFromSource',source);
      if (!project && (!referenceName || referenceName==='null'))
        blocked('REAPER returned no loaded project for the '+type+' item. Direct SDK: '+referenceName);
      check(project,'bridge exposed the same loaded project as SDK '+referenceName);
      const parentIndex = Number(await reaper.fs.readText('sdk-subproject-parent.txt'));
      await native('SelectProjectInstance',project);
      let count, name;
      try {
        count = await native('CountTracks',0);
        name = (await native('GetProjectName',0,null,256)).out.bufOut;
        same(count,trackCount,'saved child track count');
        check(/^sdk-299-child(?:\.rpp)?$/i.test(name),'saved child project identity '+name);
        if (referenceName) same(name,referenceName,'SDK project name');
        const old = await native('SelectProjectInstance',project).then(()=>null,error=>error.code);
        same(old,'INVALID_HANDLE','old epoch project handle was invalidated');
      } finally { await native('SelectProjectInstance',{projectIndex:parentIndex}); }
      if (mode==='run') {
        const item = await native('GetMediaItem',0,sourceIndex);
        const track = await native('GetMediaItemTrack',item);
        const take = await native('GetActiveTake',item);
        const source = await native('GetMediaItemTake_Source',take);
        const linked = await native('GetSubProjectFromSource',source);
        check(linked && await native('DeleteTrackMediaItem',track,item),'remove the originating RPP item');
        const removed = await native('SelectProjectInstance',linked).then(()=>null,error=>error.code);
        same(removed,'INVALID_HANDLE','project token with removed source is invalid');
      }
      return {type,count,name,referenceName,oldHandleInvalid:true,removedSourceChecked:mode==='run'};
    });

  await probe('windows-audit-osc-optional', ['CSurf_OnOscControlMessage','CSurf_OnOscControlMessage2'],
    'Checks the native optional argument modes against a learned and observable REAPER action.', async sdk => {
      if (!reference) blocked('Requires the C++ control-surface observer.');
      const section = await native('SectionFromUniqueID',0);
      const command = 40297;
      if (!(await native('CountActionShortcuts',section,command))) {
        await reaper.fs.writeText('sdk-osc-learn.txt','learn SDK fixture address',{overwrite:true});
        check(await native('DoActionShortcutDialog',await native('GetMainHwnd'),section,command,-1),'learn OSC action');
      }
      const address = '/reaweb-sdk/test-action';
      const selection = () => native('CountSelectedTracks',0);
      const expected = {};
      for (const variant of ['version1','string','number']) {
        await native('SetOnlyTrackSelected',track);
        same(await reference('probe-osc-optional '+variant),'called','direct SDK mode '+variant);
        await new Promise(resolve=>setTimeout(resolve,100));
        expected[variant] = await selection();
      }
      for (const [variant, api, ...args] of [
        ['version1','CSurf_OnOscControlMessage',null],
        ['string','CSurf_OnOscControlMessage2',null,'1'],
        ['number','CSurf_OnOscControlMessage2',1,null],
      ]) {
        same(expected[variant],0,'direct SDK triggered learned action for '+variant);
        await native('SetOnlyTrackSelected',track);
        await sdk(api,address,...args);
        await until(selection,count=>count===expected[variant],'OSC action for '+variant);
      }
      return {nativeSelectionAfter:expected};
    });

  await probe('windows-audit-lice-clip-wide',['LICE_ClipLine'],
    'Compares actual clipping far from the origin and near the signed coordinate limit with C++.',async sdk=>{
      if (!reference) blocked('Requires the C++ SDK observer.');
      const tested=[];
      for (const variant of ['p','n','o']) {
        const origin=variant==='n' ? -2147482648 : 800000;
        const row=origin+(variant==='o' ? -12 : 15);
        const expected=JSON.parse(await reference('probe-lice-clip-wide '+variant));
        const result=await sdk('LICE_ClipLine',origin-20,row,origin+110,row,origin,origin,origin+100,origin+60);
        const actual=[Number(result.returnValue),result.out.pX1Out,result.out.pY1Out,result.out.pX2Out,result.out.pY2Out];
        same(actual,expected,'SDK endpoints for '+variant);
        same(actual[0],variant==='o' ? 0 : 1,'line visibility');
        if (result.returnValue) same(actual.slice(1),[origin,row,origin+99,row],'right-exclusive rectangle');
        tested.push({variant,actual});
      }
      const unsafe=await sdk('LICE_ClipLine',-2147483648,0,2147483647,0,-10,-10,10,10).then(()=>null,error=>error.code);
      same(unsafe,'INVALID_ARGUMENT','overflowing coordinate span is rejected before the host call');
      return {tested,unsafe};
    });

  for (const [variant,first,last,pitch=0] of [['a',-.25,.25],['b',.25,1.25],['c',-.5,.75],['d',.25,1.5],['p',.25,.75,7]]) {
    await probe('windows-audit-insert-section-range-'+variant,['InsertMediaSection'],
      'Compares inserting beyond one source boundary with the C++ SDK and reads the project item.',async sdk=>{
        if (!reference) blocked('Requires the C++ SDK observer.');
        await native('SetOnlyTrackSelected',target);
        await native('SetEditCurPos',2,false,false);
        same(await native('CountTrackMediaItems',target),0,'empty fixture track');
        const expected=JSON.parse(await reference('probe-media-section-range '+variant));
        if (expected[0]<=0 || expected[1]!==1 || !(expected[2]>0))
          blocked('C++ SDK did not insert a positive-length media section: '+JSON.stringify(expected));
        const result=await sdk('InsertMediaSection',directory+'/source.wav',0,first,last,pitch);
        const item=await native('GetTrackMediaItem',target,0);
        check(item,'host inserted the item');
        try {
          same(result,expected[0],'SDK return status');
          same(await native('CountTrackMediaItems',target),expected[1],'inserted item count');
          const take=await native('GetActiveTake',item);
          const length=await native('GetMediaItemInfo_Value',item,'D_LENGTH');
          const offset=await native('GetMediaItemTakeInfo_Value',take,'D_STARTOFFS');
          near(length,expected[2],'real item length');
          near(offset,expected[3],'real take offset');
          if(pitch) {
            const actual=await native('GetMediaItemTakeInfo_Value',take,'D_PITCH');
            near(actual,expected[4],'take pitch matches C++');
            near(actual,pitch,'semitones applied');
            return {first,last,length,offset,pitch:actual};
          }
          return {first,last,length,offset};
        } finally { await native('DeleteTrackMediaItem',target,item); }
      });
  }

  const waveData = async filename => {
    const bytes=Uint8Array.from(await reaper.fs.readBinary(filename));
    const data=new DataView(bytes.buffer);
    check(bytes.length>=12 && data.getUint32(0)===0x52494646 && data.getUint32(8)===0x57415645,'rendered PCM WAVE');
    for (let offset=12; offset+8<=bytes.length;) {
      const length=data.getUint32(offset+4,true);
      check(offset+8+length<=bytes.length,'complete WAVE chunk');
      if (data.getUint32(offset)===0x64617461) return bytes.subarray(offset+8,offset+8+length);
      offset+=8+length+(length&1);
    }
    throw Error('WAVE data chunk missing');
  };
  for (const [variant,first,last,rate] of [['a',-.25,.25,1],['b',.25,1.25,1],['f',.25,.75,256],
    ['c',-.5,.75,1],['d',.25,1.5,1],['g',.25,.75,512],['h',0,.0008,.00125]]) {
    await probe('windows-audit-render-section-range-'+variant,['RenderFileSection'],
      'Compares a new sectional render mode with the C++ SDK and opens the resulting file.',async (sdk,mode)=>{
        if (!reference) blocked('Requires the C++ SDK observer.');
        const expected=JSON.parse(await reference('probe-render-section-range '+variant));
        if (expected[0]!==1 || !(expected[1]>0))
          blocked('C++ SDK did not produce a positive-length file: '+JSON.stringify(expected));
        const filename='sdk-284-'+variant+'-'+mode+'.wav';
        const out=directory+'/'+filename;
        same(await sdk('RenderFileSection',directory+'/source.wav',out,first,last,rate),true,'SDK render success');
        const source=await native('PCM_Source_CreateFromFile',out);
        check(source,'REAPER can open the rendered file');
        try {
          const length=(await native('GetMediaSourceLength',source,null)).returnValue;
          near(length,expected[1],'rendered file duration');
          const actual=await waveData(filename), nativeBytes=await waveData(expected[2]);
          check(actual.length>0 && actual.length===nativeBytes.length &&
            actual.every((byte,index)=>byte===nativeBytes[index]),'rendered PCM bytes match the direct SDK file');
          return {first,last,rate,length,pcmBytes:actual.length};
        } finally { await native('PCM_Source_Destroy',source); }
      });
  }

  await probe('windows-audit-evidence-render-section-unavailable',['RenderFileSection'],
    'Compares playback and unavailable file failures with C++ without leaving an output.',async sdk=>{
      const output=directory+'/sdk-03103-unavailable.wav';
      const src=directory+'/source.wav';
      const result=async (variant,source,dest)=>{
        const [referenceStatus]=JSON.parse(await reference('probe-render-section-range '+variant));
        same(referenceStatus,0,'C++ render fails for '+variant);
        same(await sdk('RenderFileSection',source,dest,.25,.75,1),false,'same result as native SDK');
        check(!await native('file_exists',output),'no output was created');
      };
      await result('i',directory+'/sdk-03103-missing.wav',output);
      await result('o',src,directory+'/sdk-03103-missing-dir/unavailable.wav');
      try {
        await native('OnPlayButton');
        await until(()=>native('GetPlayState'),state=>(state&1)!==0,'transport playing');
        await result('p',src,output);
        return {missingSource:false,missingDestinationParent:false,playing:false};
      } finally { await native('OnStopButton'); }
    });

  await probe('windows-audit-disk-write-counts',['GetPreferredDiskWriteMode'],
    'Compares both SDK write-buffer counts and disk options with direct C++ reads.',async sdk=>{
      if (!reference) blocked('Requires the C++ SDK observer.');
      const expected=JSON.parse(await reference('probe-disk-write-counts'));
      check(expected[1]!==-101 && expected[2]!==-103,'C++ initialized both buffer counts');
      const {returnValue,out}=await sdk('GetPreferredDiskWriteMode',null,null,null);
      same(returnValue,null,'SDK void result');
      const actual=[out.mode,out.nb,out.nbMax,out.bs];
      same(actual,expected,'direct SDK mode, initial and maximum buffers, and block size');
      return {mode:out.mode,initial:out.nb,maximum:out.nbMax,blockSize:out.bs};
    });

  await probe('windows-audit-viewport-optional',['my_getViewport'],
    'Compares the default work area, full monitor bounds and a far-away rectangle with direct C++.',async sdk=>{
      if (!reference) blocked('Requires the C++ SDK observer.');
      const found={};
      for (const [variant,rect,workArea] of [
        ['w',null,true],['m',null,false],['f',[750000,-700000,750120,-699900],true],
      ]) {
        const expected=JSON.parse(await reference('probe-viewport-optional '+variant));
        check(expected[2]>expected[0] && expected[3]>expected[1],'real native monitor extent');
        const result=await sdk('my_getViewport',null,rect,workArea);
        same(result.out.r,expected,'SDK monitor output for '+variant);
        found[variant]=result.out.r;
      }
      return {viewports:found};
    });

  await probe('windows-audit-docker-reset',['Dock_UpdateDockID'],
    'Compares a scratch Docker preference reset with the Windows C++ SDK.',async (sdk,mode)=>{
      if (!reference) blocked('Requires the C++ SDK observer.');
      const expected=JSON.parse(await reference('probe-docker-reset'));
      if (expected[1]!==15 || expected[2]!==-1) blocked('SDK did not clear the isolated Docker preference: '+JSON.stringify(expected));
      const key='sdk_285_dock_'+mode;
      const read=()=>native('GetConfigWantsDock',key);
      const original=await read();
      try {
        await sdk('Dock_UpdateDockID',key,15);
        same(await read(),15,'assigned the last Docker slot');
        await sdk('Dock_UpdateDockID',key,-1);
        same(await read(),-1,'cleared SDK Docker preference');
        return {assigned:15,cleared:-1};
      } finally { if (original>=0) await native('Dock_UpdateDockID',key,original); }
    });

  await probe('windows-audit-lice-put-coordinates',['LICE_PutPixel'],
    'Compares real writes, extreme signed coordinates and a null bitmap with the SDK.',async sdk=>{
      if (!reference) blocked('Requires the C++ SDK observer.');
      const results=[];
      for (const [mode,variant] of [[0,'m'],[1,'s']]) {
        const expected=JSON.parse(await reference('probe-lice-put-coordinates '+variant));
        same(expected,[0,0xff00ff00,0,0],'direct SDK painted exactly one pixel');
        const bitmap=await native('LICE_CreateBitmap',mode,2,2);
        try {
          await native('LICE_Clear',bitmap,0);
          await sdk('LICE_PutPixel',bitmap,1,0,0xff00ff00,1,0);
          await sdk('LICE_PutPixel',bitmap,-2147483648,0,0xff0000ff,1,0);
          await sdk('LICE_PutPixel',bitmap,0,2147483647,0xff0000ff,1,0);
          same(await sdk('LICE_PutPixel',null,0,0,0xff0000ff,1,0),null,'native void with a null bitmap');
          const pixels=await native('method',bitmap,'ReadPixels',0,0,2,2);
          same(pixels,expected,'effective native pixels');
          results.push({mode,pixels});
        } finally { await native('LICE__Destroy',bitmap); }
      }
      return {results};
    });

  await probe('windows-audit-lice-signed-char',['LICE_DrawChar'],
    'Compares native signed char values and a visible ASCII character on an actual bitmap.',async sdk=>{
      if (!reference) blocked('Requires the C++ SDK observer.');
      const expected=JSON.parse(await reference('probe-lice-signed-char'));
      check(expected[0]===0 && expected[1]===0 && expected[2]>0,'C++ signed and visible character controls');
      const bitmap=await native('LICE_CreateBitmap',0,8,8);
      try {
        const results=[];
        for (const value of [-128,-1,65]) {
          await native('LICE_Clear',bitmap,0);
          await sdk('LICE_DrawChar',bitmap,0,0,value,0xffffffff,1,0);
          const pixels=await native('method',bitmap,'ReadPixels',0,0,8,8);
          results.push(pixels.filter(Boolean).length);
        }
        same(results,expected,'signed character behavior and glyph coverage');
        return {results};
      } finally { await native('LICE__Destroy',bitmap); }
    });

  await probe('windows-audit-dirty-empty',['MarkTrackItemsDirty'],
    'Compares the all-null SDK call and the project change state in a saved isolated project.',async (sdk,mode)=>{
      if (!reference) blocked('Requires the C++ SDK observer.');
      await native('Main_SaveProjectEx',0,directory+'/sdk-287-dirty-'+mode+'.rpp',8);
      const expected=JSON.parse(await reference('probe-dirty-empty'));
      const dirtyBefore=await native('IsProjectDirty',0);
      const revision=await native('GetProjectStateChangeCount',0);
      same(await sdk('MarkTrackItemsDirty',null,null),null,'SDK void result');
      const observed=[dirtyBefore,await native('IsProjectDirty',0),(await native('GetProjectStateChangeCount',0))-revision];
      same(observed,expected,'all-null state matches the C++ host call');
      return {dirtyBefore,dirtyAfter:observed[1],revisionDelta:observed[2]};
    });

  await probe('windows-audit-command-output',['kbd_RunCommandThroughHooks'],
    'Reads an installed action hook result and its SDK command ID through both representations.',async sdk=>{
      if (!reference) blocked('Requires the C++ hook fixture.');
      const expected=JSON.parse(await reference('probe-command-output'));
      const command=await native('NamedCommandLookup','_REAWEBSDKFIXTUREACTION');
      const section=await native('SectionFromUniqueID',0);
      same(expected,[1,command],'C++ action hook consumed the fixture command');
      const read=()=>reaper.fs.readText('surface.txt').catch(()=>'');
      const before=(await read()).length;
      const result=await sdk('kbd_RunCommandThroughHooks',section,{value:command},66,27,2,null);
      same([Number(result.returnValue),result.out.actionCommandID],expected,'SDK status and final command ID');
      const log=(await read()).slice(before);
      for (const record of ['command '+command,'value 66','hardware 27','relative 2'])
        check(log.includes(record),'hook observed '+record);
      same(await sdk('kbd_RunCommandThroughHooks',section,command,66,27,2,null),true,'number argument still returns boolean');
      return {sdkCommandID:expected[1],consumed:true,legacyBoolean:true,commandRemapped:expected[1]!==command};
    });

  await probe('windows-audit-config-persist',['set_config_var_string'],
    'Checks memory-only, global and project-default writes against the actual isolated REAPER INI.',async sdk=>{
      if (!reference) blocked('Requires the C++ SDK config observer.');
      const keys=(await reference('probe-config-kinds')).split('|');
      if (!keys[0] || !keys[1]) blocked('C++ did not find both configuration types: '+JSON.stringify(keys));
      const state=[];
      for (const [offset,key] of keys.entries()) {
        const kind=offset+1;
        const memory=async ()=>(await native('get_config_var_string',key,null,64)).out.bufOut;
        const disk=()=>reference('probe-config-disk '+key);
        const start=await memory();
        const stored=await disk();
        const changed=String(Number(start)+1);
        try {
          same(await sdk('set_config_var_string',key,changed,0),kind,'SDK kind for memory-only '+key);
          same(Number(await memory()),Number(changed),'memory changed for '+key);
          same(await disk(),stored,'persist=0 kept the INI unchanged');
          same(await sdk('set_config_var_string',key,changed,kind),kind,'SDK persistent result '+key);
          const persisted=await disk();
          same(Number(persisted),Number(changed),'actual INI field changed');
          state.push({key,kind,stored,persisted});
        } finally {
          await native('set_config_var_string',key,start,kind);
          if (stored==='<missing>') await native('set_config_var_string',key,'=delete=',3);
          else await native('set_config_var_string',key,stored,3);
          await native('set_config_var_string',key,start,0);
        }
        same(await disk(),stored,'isolated INI restored');
        same(Number(await memory()),Number(start),'original memory value restored');
      }
      return {state};
    });

  await probe('windows-audit-format-level', ['mkvolstr','mkpanstr','mkvolpanstr'],
    'Compares the SDK fixed output buffers for volume, pan, and the combined display text.', async sdk => {
      if (!reference) blocked('Requires the C++ observer.');
      const states=[];
      for (const [variant,volume,pan] of [['a',.5,-.25],['b',1,.75],['c',0,0]]) {
        const expected=JSON.parse(await reference('probe-format-level '+variant));
        const actual=[
          (await sdk('mkvolstr',null,volume)).out.strNeed64,
          (await sdk('mkpanstr',null,pan)).out.strNeed64,
          (await sdk('mkvolpanstr',null,volume,pan)).out.strNeed64,
        ];
        same(actual,expected,'verbatim native formatting');
        check(actual.every(Boolean),'all SDK fields were written');
        states.push({volume,pan,display:actual});
      }
      check(new Set(states.map(row=>row.display[2])).size===states.length,'different inputs produced different displays');
      return {states};
    });

  await probe('windows-audit-directory-size-t', ['RecursiveCreateDirectory'],
    'Compares actual nested directory creation with the C++ SDK using nonzero size_t values.', async (sdk,mode) => {
      if (!reference) blocked('Requires the C++ observer.');
      const nativeResult = Number(await reference('probe-directory-reserved'));
      check(Number.isInteger(nativeResult),'C++ returned a directory result');
      await native('EnumerateSubdirectories',directory+'/sdk-295-native',-1);
      same(await native('EnumerateSubdirectories',directory+'/sdk-295-native',0),'nested','C++ directory exists after SIZE_MAX');
      const folder = 'sdk-295-'+mode;
      const reserve = {uint64:'18446744073709551615'};
      check(await sdk('RecursiveCreateDirectory',directory+'/'+folder+'/number',4294967296)>0,'safe number above uint32');
      check(await sdk('RecursiveCreateDirectory',directory+'/'+folder+'/uint64',reserve)>0,'exact SIZE_MAX');
      const parent=directory+'/'+folder;
      await native('EnumerateSubdirectories',parent,-1);
      const entries=[await native('EnumerateSubdirectories',parent,0),await native('EnumerateSubdirectories',parent,1)];
      same(entries.sort(),['number','uint64'],'both directories were created by the host');
      for (const child of ['number','uint64']) {
        await reaper.fs.writeText(folder+'/'+child+'/probe.txt',child);
        same(await reaper.fs.readText(folder+'/'+child+'/probe.txt'),child,'created child is writable');
      }
      await reaper.fs.writeText('sdk-295-native/nested/'+mode+'.txt',mode);
      const invalid = await sdk('RecursiveCreateDirectory',directory+'/'+folder+'/overflow',
        {uint64:'18446744073709551616'}).then(()=>null,error=>error.code);
      same(invalid,'INVALID_ARGUMENT','unsigned size_t overflow rejected');
      return {numeric:4294967296,wide:reserve.uint64,created:true,overflow:invalid};
    });

  await probe('windows-audit-midi-text-query', ['MIDI_GetTextSysexEvt'],
    'Compares meta-event reads with omitted bytes and omitted size against C++ SDK calls on the same take.', async sdk => {
      if (!reference) blocked('Requires the C++ observer.');
      const bytes = [97,117,100,105,116];
      const index = (await native('MIDI_CountEvts',take,null,null,null)).out.textsyxevtcntOut;
      check(await native('MIDI_InsertTextSysexEvt',take,false,false,384,1,bytes,bytes.length),'insert actual text event');
      try {
        const expected = JSON.parse(await reference('probe-midi-text-query '+index));
        check(expected[0]===1 && expected[4]===1,'SDK read with either omission');
        const omitted = {omit:true};
        const buffered = await native('MIDI_GetTextSysexEvt',take,index,omitted,omitted,null,null,null,64);
        same([buffered.returnValue,buffered.out.typeOutOptional,buffered.out.msgOptional],[true,1,bytes],
          'buffered control returns the actual text type and payload');
        const read = capacity => sdk('MIDI_GetTextSysexEvt',take,index,omitted,omitted,null,null,null,capacity);
        const withLength = await read(0);
        const withoutLength = await read(null);
        same([Number(withLength.returnValue),withLength.out.ppqposOutOptional,withLength.out.typeOutOptional,withLength.out.msgOptional_sz,
          Number(withoutLength.returnValue),withoutLength.out.ppqposOutOptional,withoutLength.out.typeOutOptional],
          expected,'host parity with and without length pointer');
        same([withLength.out.msgOptional,withoutLength.out.msgOptional,withoutLength.out.msgOptional_sz],
          [null,null,null],'omitted output fields');
        return {position:expected[1],typeWithoutMessage:expected[2],typeWithMessage:buffered.out.typeOutOptional,
          lengthWithNullMessage:expected[3],omittedLength:true};
      } finally { await native('MIDI_DeleteTextSysexEvt',take,index); }
    });

  const bulkCapacity = 1024*1024+4096;
  const bulkLength = 1024*1024+96;
  const bulkBytes = Uint8Array.from({length:bulkLength},(_,index)=>65+index%26);
  const createBuffer = (size,initial=[]) => native('realloc_cmd_register_buf',initial,size);
  const releaseBuffer = buffer => reaper.native.release(buffer);
  const readBytes = (buffer,start,length) => native('method',buffer,'ReadBytes',start,length);
  const writeBytes = (buffer,start,bytes) => native('method',buffer,'WriteBytes',start,Array.from(bytes));
  const checksum = (bytes,initial=2166136261) => {
    let hash=initial;
    for (const byte of bytes) hash=Math.imul(hash^byte,16777619);
    return hash>>>0;
  };
  const writeBulk = async (buffer,bytes,start=0) => {
    for (let offset=0; offset<bytes.length; offset+=16384)
      await writeBytes(buffer,start+offset,bytes.subarray(offset,offset+16384));
  };
  const hashBuffer = async (buffer,length) => {
    let hash=2166136261;
    for (let offset=0; offset<length; offset+=16384)
      hash=checksum(await readBytes(buffer,offset,Math.min(16384,length-offset)),hash);
    return hash;
  };

  await probe('windows-audit-project-notes-wide',['GetSetProjectNotes'],
    'Writes and reads project notes larger than 256 KiB and compares the exact C++ checksum.',async sdk=>{
      const api='GetSetProjectNotes';
      const original=(await native(api,0,false,null,4096)).out.notesNeedBig;
      const payload=Uint8Array.from({length:270001},(_,i)=>i===270000 ? 0 : 65+i%26);
      const capacity=payload.length+16;
      const input=await createBuffer(payload.length);
      const output=await createBuffer(capacity+1);
      try {
        await writeBulk(input,payload);
        await writeBytes(output,capacity,[113]);
        await sdk(api,0,true,input,0);
        const expected=(await reference(`probe-audit-sdk-values projectnotes 0 ${capacity} -`)).split(' ').map(Number);
        const digest=checksum(payload.subarray(0,-1));
        same(expected,[1,payload.length-1,digest],'C++ read the entire note');
        const actual=await sdk(api,0,false,output,capacity);
        same(actual.out.notesNeedBig,output,'long notes returned as a document buffer');
        same(await hashBuffer(output,payload.length-1),digest,'every written byte matches C++');
        same(await readBytes(output,capacity,1),[113],'capacity excludes the caller tail');
        return {length:payload.length-1,digest,ignoredWriteCapacity:0};
      } finally {
        await native(api,0,true,original??'',0);
        await releaseBuffer(input);
        await releaseBuffer(output);
      }
    });

  await probe('windows-audit-lyrics-wide-output',['GetTrackMIDILyrics'],
    'Compares host-driven growth above 256 KiB with C++, including the terminal NUL.',async sdk=>{
      const before=(await native('GetTrackMIDILyrics',track,2,null,65536)).out.bufOutWantNeedBig;
      const output=await createBuffer(8);
      try {
        const expected=JSON.parse(await reference('probe-midi-lyrics-buffer seed-wide'));
        check(expected[3] && expected[4]>=262144 && expected[6],'C++ prepared the complete lyric payload');
        const result=await sdk('GetTrackMIDILyrics',track,2,output,8);
        same([result.returnValue,result.out.bufOutWantNeedBig,result.out.bufOutWantNeedBig_sz],
          [true,output,expected[7]],'grown result retains the allocated handle');
        same(await hashBuffer(output,expected[4]),expected[5],'all lyrics match C++');
        same(await readBytes(output,expected[4],1),[0],'terminal NUL retained');
        return {length:expected[4],hash:expected[5],grown:true};
      } finally {
        await native('SetTrackMIDILyrics',track,2,before??'');
        await releaseBuffer(output);
      }
    });

  await probe('windows-audit-document-buffer-budget',['realloc_cmd_register_buf','realloc_cmd_ptr'],
    'Checks document allocation accounting, failed growth without mutation, and reuse after release.',async sdk=>{
      const mib=1024*1024;
      const buffer=await sdk('realloc_cmd_register_buf',[7,9],8*mib);
      let sibling;
      try {
        same(await sdk('realloc_cmd_register_buf',[],9*mib).then(()=>null,e=>e.code),'HANDLE_LIMIT','shared document budget');
        sibling=await sdk('realloc_cmd_register_buf',[8],8*mib);
        same(await sdk('realloc_cmd_ptr',buffer,8*mib,9*mib).then(()=>null,e=>e.code),'HANDLE_LIMIT','cannot exceed budget through growth');
        same(await readBytes(buffer,0,2),[7,9],'failed growth preserves data');
        await releaseBuffer(sibling);
        sibling=null;
        same(await sdk('realloc_cmd_ptr',buffer,8*mib,9*mib),true,'release returns capacity to the budget');
        same(await readBytes(buffer,9*mib-1,1),[0],'matching extended storage');
        same(await readBytes(buffer,0,2),[7,9],'growth retains initial bytes');
        return {budget:16*mib,largerBuffer:9*mib,rollback:true};
      } finally {
        if(sibling) await releaseBuffer(sibling);
        await releaseBuffer(buffer);
      }
    });

  const referenceBuffer = async (kind,index,capacity) => {
    if (!reference) blocked('Requires the C++ SDK observer.');
    return JSON.parse(await reference('probe-midi-document-buffer '+kind+' '+index+' '+capacity));
  };
  const withBulkTake = async verify => {
    const saved = await native('MIDI_GetAllEvts',take,null,4096);
    check(saved.returnValue,'snapshot the fixture take');
    try { return await verify(); }
    finally {
      check(await native('MIDI_SetAllEvts',take,saved.out.bufOutNeedBig,saved.out.bufOutNeedBig_sz),'restore fixture take');
    }
  };
  const seedBulkText = async (sdk=native) => {
    const record=new Uint8Array(9+2+bulkLength+9+3);
    const header=new DataView(record.buffer);
    header.setInt32(0,384,true);
    header.setUint32(5,bulkLength+2,true);
    record.set([0xff,1],9);
    record.set(bulkBytes,11);
    header.setInt32(11+bulkLength,3840-384,true);
    header.setUint32(16+bulkLength,3,true);
    record.set([0xb0,0x7b,0],20+bulkLength);
    const buffer=await createBuffer(record.length);
    try {
      await writeBulk(buffer,record);
      check(await sdk('MIDI_SetAllEvts',take,buffer,record.length),'seed one MIDI text event larger than 1 MiB');
    } finally { await releaseBuffer(buffer); }
  };
  const verifyBulkRead = async (kind,api,field,call) => {
    const expected=await referenceBuffer(kind,0,bulkCapacity);
    check(expected[0]===1 && expected[1]>65536 && expected[1]<bulkCapacity,'C++ returned the large payload');
    const output=await createBuffer(bulkCapacity);
    try {
      await writeBytes(output,expected[1],[191,193]);
      const result=await call(output,bulkCapacity);
      check(result.returnValue===true && result.out[field].handle===output.handle,api+' output handle');
      same(result.out[field+'_sz'],expected[1],'SDK byte count');
      same(await hashBuffer(output,expected[1]),expected[2],'exact C++ byte checksum');
      same(await readBytes(output,expected[1],2),[191,193],'unchanged buffer tail');
      const tooLarge=await call(output,bulkCapacity+1).then(()=>null,error=>error.code);
      same(tooLarge,'INVALID_ARGUMENT','capacity beyond allocation rejected');
      return {bytes:expected[1],hash:expected[2],position:expected[3],type:expected[4]};
    } finally { await releaseBuffer(output); }
  };

  await probe('windows-audit-midi-bulk-stream', ['MIDI_GetAllEvts','MIDI_SetAllEvts'],
    'Reads an actual large packed MIDI stream into a document buffer and compares the C++ bytes and short-buffer result.',
    async sdk=>withBulkTake(async()=>{
      await seedBulkText(sdk);
      const read=(output,size)=>sdk('MIDI_GetAllEvts',take,output,size);
      const observed=await verifyBulkRead('stream','MIDI_GetAllEvts','bufOutNeedBig',read);
      const small=await createBuffer(17,Array(17).fill(137));
      try {
        const expected=await referenceBuffer('stream',0,16);
        const result=await read(small,16);
        same([Number(result.returnValue),result.out.bufOutNeedBig_sz],[expected[0],expected[1]],'small buffer SDK status and count');
        const copied=expected[0] ? expected[1] : 0;
        if (expected[0]) {
          same(result.out.bufOutNeedBig.handle,small.handle,'short successful read returns the handle');
          same(await hashBuffer(small,copied),expected[2],'short read matches native bytes');
        } else same(result.out.bufOutNeedBig,null,'failed read returns no output handle');
        same(await readBytes(small,copied,17-copied),Array(17-copied).fill(137),'untouched suffix after a short read');
        const oversize=await read(small,18).then(()=>null,error=>error.code);
        same(oversize,'INVALID_ARGUMENT','capacity beyond allocation rejected');
        await releaseBuffer(small);
        const stale=await read(small,16).then(()=>null,error=>error.code);
        same(stale,'INVALID_HANDLE','released destination rejected');
        return {...observed,shortStatus:expected[0],shortReported:expected[1],stale};
      } finally { await releaseBuffer(small).catch(()=>{}); }
    }));

  for (const [kind,api,field,tail] of [
    ['event','MIDI_GetEvt','msgOut',[]],
    ['text','MIDI_GetTextSysexEvt','msgOptional',[null]],
  ]) {
    await probe('windows-audit-midi-bulk-'+kind,[api],
      'Reads a MIDI message larger than 1 MiB into a managed buffer and checks the SDK checksum.',
      async sdk=>withBulkTake(async()=>{
        await seedBulkText();
        return verifyBulkRead(kind,api,field,
          (output,size)=>sdk(api,take,0,null,null,null,...tail,output,size));
      }));
  }

  await probe('windows-audit-midi-bulk-failed',['MIDI_GetEvt','MIDI_GetTextSysexEvt'],
    'Verifies the SDK failure status and destination preservation for an absent MIDI event.',async sdk=>{
      for (const [kind,api,field,tail] of [
        ['event','MIDI_GetEvt','msgOut',[]],
        ['text','MIDI_GetTextSysexEvt','msgOptional',[null]],
      ]) {
        const destination=await createBuffer(32,[93,95]);
        try {
          const expected=await referenceBuffer(kind,10000,32);
          const missing=await sdk(api,take,10000,null,null,null,...tail,destination,32);
          same(expected[0],0,'native SDK reports no event');
          same([Number(missing.returnValue),missing.out[field+'_sz']],[0,expected[1]],'invalid event status and length');
          same(missing.out[field],null,'failed read returns no output buffer');
          same(await readBytes(destination,0,2),[93,95],'failed read leaves destination unmodified');
        } finally { await releaseBuffer(destination); }
      }
      return {failedReadPreserved:true};
    });

  for (const [api,kind,replace] of [
    ['MIDI_InsertEvt','event',false],['MIDI_SetEvt','event',true],
    ['MIDI_InsertTextSysexEvt','text',false],['MIDI_SetTextSysexEvt','text',true],
  ]) {
    await probe('windows-audit-midi-bulk-'+api,[api],
      'Passes a managed payload to REAPER and verifies the complete written event through direct C++ SDK readback.',
      async sdk=>withBulkTake(async()=>{
        const text=kind==='text';
        const payload=text ? bulkBytes : new Uint8Array(bulkLength+2);
        if (!text) {
          payload[0]=0xf0;
          payload.set(bulkBytes,1);
          payload[payload.length-1]=0xf7;
        }
        if (replace) check(await native('MIDI_InsertTextSysexEvt',take,false,false,384,-1,[65,66],2),'seed the replaced event');
        const input=await createBuffer(payload.length+2);
        try {
          await writeBulk(input,payload);
          await writeBytes(input,payload.length,[93,97]);
          const args=replace ? [take,0,null,null,768] : [take,false,false,384];
          if (text) args.push(1);
          args.push(input,payload.length);
          if (replace) args.push(false);
          check(await sdk(api,...args), 'host accepted the managed input');
          const expected=await referenceBuffer(kind,0,bulkCapacity);
          same(expected.slice(0,3),[1,payload.length,checksum(payload)],'C++ reads back all submitted bytes');
          same(expected[3],replace ? 768 : 384,'event position');
          if (text) same(expected[4],1,'event type');
          same(await readBytes(input,payload.length,2),[93,97],'input tail remains untouched');
          return {bytes:expected[1],hash:expected[2],position:expected[3],type:expected[4]};
        } finally { await releaseBuffer(input); }
      }));
  }

  await probe('windows-audit-midi-bulk-recent',['MIDI_GetRecentInputEvent'],
    'Reads a real virtual MIDI keyboard event with a capacity above 64 KiB and compares the native bytes.',
    async sdk=>{
      const output=await createBuffer(bulkCapacity,[19,23,29,31]);
      try {
        await native('StuffMIDIMessage',0,0x90,74,93);
        await until(async ()=>(await native('MIDI_GetRecentInputEvent',0,null,32,null,null,null,null)).out.bufOut,
          bytes=>bytes?.[0]===0x90 && bytes[1]===74 && bytes[2]===93,'actual virtual MIDI note');
        const expected=await referenceBuffer('recent',0,bulkCapacity);
        same(expected.slice(0,3),[1,3,checksum([0x90,74,93])],'native event oracle');
        const event=await sdk('MIDI_GetRecentInputEvent',0,output,bulkCapacity,null,null,null,null);
        check(event.returnValue!==0 && event.out.bufOut.handle===output.handle,'real event returned to the managed buffer');
        same([event.out.bufOut_sz,await readBytes(output,0,4)],[3,[0x90,74,93,31]],'bytes and untouched tail');
        return {bytes:3,capacity:bulkCapacity,tail:31};
      } finally {
        await native('StuffMIDIMessage',0,0x80,74,0);
        await releaseBuffer(output);
      }
    });

  await probe('windows-audit-lice-pixel-int32',['LICE_GetPixel'],
    'Checks actual pixels, full SDK integer coordinates and an omitted bitmap against C++ reads.', async sdk=>{
      if (!reference) blocked('Requires the C++ SDK observer.');
      const results=[];
      for (const [mode,variant] of [[0,'m'],[1,'s']]) {
        const bitmap=await native('LICE_CreateBitmap',mode,2,2);
        try {
          await native('LICE_PutPixel',bitmap,1,0,0xff00ff00,1,0);
          const expected=JSON.parse(await reference('probe-lice-sdk-pixel '+variant));
          same(expected,[0xff00ff00,0,0,0],'native source pixel and misses');
          const actual=[
            await sdk('LICE_GetPixel',bitmap,1,0),
            await sdk('LICE_GetPixel',bitmap,-2147483648,0),
            await sdk('LICE_GetPixel',bitmap,0,2147483647),
            await sdk('LICE_GetPixel',null,0,0),
          ];
          same(actual,expected,'native pixel parity');
          results.push({mode,values:actual});
        } finally { await native('LICE__Destroy',bitmap); }
      }
      return {results};
    });

  await probe('windows-audit-lice-scaled-flip',['LICE_ScaledBlit'],
    'Flips in each axis using negative source or destination extents and compares the rendered pixels with C++.',
    async sdk=>{
      if (!reference) blocked('Requires the C++ SDK observer.');
      const source=await native('LICE_CreateBitmap',0,2,2);
      const dest=await native('LICE_CreateBitmap',0,2,2);
      try {
        const palette=[0xffff0000,0xff00ff00,0xff0000ff,0xffffffff];
        for (let i=0;i<4;i++) await native('LICE_PutPixel',source,i%2,i>>1,palette[i],1,0);
        const results={};
        for (const variant of ['x','y','h','v']) {
          const dx=variant==='x',dy=variant==='y',sx=variant==='h',sy=variant==='v';
          await native('LICE_Clear',dest,0);
          const expected=JSON.parse(await reference('probe-lice-sdk-flip '+variant));
          await sdk('LICE_ScaledBlit',dest,source,dx?2:0,dy?2:0,dx?-2:2,dy?-2:2,
            dx?-.25:sx?1.75:.25,dy?-.25:sy?1.75:.25,sx?-2:2,sy?-2:2,1,0);
          const actual=[];
          for (let i=0;i<4;i++) actual.push(await native('LICE_GetPixel',dest,i%2,i>>1));
          same(actual,expected,'SDK rendered pixels for '+variant);
          same(actual,(dx || sx) ? [palette[1],palette[0],palette[3],palette[2]]
            : [palette[2],palette[3],palette[0],palette[1]],'actual reflected bitmap');
          results[variant]=actual;
        }
        return {results};
      } finally {
        await native('LICE__Destroy',dest);
        await native('LICE__Destroy',source);
      }
    });

  await probe('windows-audit-stuff-midi-current-channel', ['StuffMIDIMessage'],
    'Observes Note On and Note Off after mode 2 routes them through the virtual keyboard channel.', async sdk => {
      const read = async () => (await native('MIDI_GetRecentInputEvent',0,null,64,null,null,null,null)).out.bufOut;
      try {
        await sdk('StuffMIDIMessage',2,0x95,73,91);
        const on = await until(read,bytes=>bytes?.[1]===73 && bytes[2]===91,'current-channel Note On');
        await sdk('StuffMIDIMessage',2,0x85,73,0);
        const off = await until(read,bytes=>bytes?.[1]===73 && bytes[2]===0,'current-channel Note Off');
        same(on[0],0x90,'Note On uses the isolated default VKB channel');
        same(off[0],0x80,'Note Off uses the same VKB channel');
        return {on:on.slice(0,3),off:off.slice(0,3)};
      } finally { await native('StuffMIDIMessage',2,0x85,73,0); }
    });

  await probe('windows-audit-sdk-sink-extension',['PCM_Sink_GetExtension'],
    'Matches C++ file extensions for two installed encoder tags and an unknown tag.',async sdk=>{
      const pairs=[];
      for (const [tag,suffix] of [['evaw','wav'],['calf','flac']]) {
        const expected=await reference('probe-audit-sink-extension '+tag);
        const ext=await sdk('PCM_Sink_GetExtension',Array.from(bytesFor(tag)),4);
        check(ext?.toLowerCase().endsWith(suffix),'extension for '+tag);
        same(ext,expected,'native encoder extension');
        pairs.push({tag,extension:ext});
      }
      const invalidTag=await sdk('PCM_Sink_GetExtension',[0,0,0,0],4).then(()=>null,e=>e.code);
      same(invalidTag,'','unknown tag returns an empty extension');
      return {pairs,invalidTag};
    });

  for (const [route,startName,stopName] of [['output','PlayPreview','StopPreview'],
      ['track','PlayTrackPreview2','StopTrackPreview2']]) {
    await probe('windows-audit-sdk-preview-'+route,[startName],
      'Compares SDK start, cursor advance, decoded peak and stop on an isolated WAV preview.',async sdk=>{
        const direct=command=>reference('probe-audit-preview '+command);
        const meter=()=>native('Track_GetPeakInfo',target,0);
        if (route==='track') await until(meter,value=>value<.00001,'target track silent before C++ preview');
        const [nativePosition,nativePeak]=await (async()=>{
          try {
            check(Number(await direct(route))>0,'C++ preview starts');
            return await until(()=>direct('read').then(v=>v.split(' ').map(Number)),
              ([position,peak])=>position>.135 && peak>0,'C++ preview advances with audio');
          } finally { same(await direct('stop'),'1','C++ preview stops'); }
        })();
        if (route==='track') await until(meter,value=>value<nativePeak*.1,'target track silent after C++ stop');
        const source=await native('PCM_Source_CreateFromFile',directory+'/source.wav');
        check(source,'opened fixture WAV');
        let preview;
        try {
          const params={source,loop:true,volume:.01,position:.125,
            ...(route==='track' ? {track:target} : {outputChannel:0})};
          const started=route==='track' ? await sdk(startName,0,params) : await sdk(startName,params);
          preview=started.out.preview;
          check(started.returnValue>0 && handle(preview),'bridge preview starts');
          const {position,peak}=await until(async()=>{
            const state=await reaper.native.read(preview);
            return route==='track' ? {...state,peak:[await meter()]} : state;
          },
            value=>value.position>.135 && Math.max(...value.peak)>0,'bridge preview advances with audio');
          const stopped=route==='track' ? await native(stopName,0,preview) : await native(stopName,preview);
          check(stopped,'bridge preview stops');
          const released=await reaper.native.read(preview).then(()=>null,e=>e.code);
          preview=null;
          same(released,'INVALID_HANDLE','stopped preview handle');
          if (route==='track') await until(meter,value=>value<Math.max(...peak)*.1,'target track silent after bridge stop');
          return {route,nativePosition,nativePeak,position,peak,released};
        } finally {
          if (preview) await reaper.native.release(preview);
          await native('PCM_Source_Destroy',source);
        }
      });
  }

  await probe('windows-audit-sdk-plugin-export',['plugin_getapi'],
    'Matches SDK export identity for two live symbols, invokes the resolved names, and checks a missing symbol.',async sdk=>{
      const exports=[];
      for (const [name,args] of [['CountTracks',[0]],['GetAppVersion',[]]]) {
        same(await reference('probe-audit-plugin-export '+name),'1','native export identity');
        const found=await sdk('plugin_getapi',name);
        same(found,name,'safe SDK export name');
        const result=await reaper.native.run('return globalThis[input.name](...input.args)',{name:found,args});
        same(result,await native(name,...args),'resolved export returns the live SDK value');
        exports.push({name,result});
      }
      const absent='ReaWebAPI_fixture_missing_sdk_export';
      same(await reference('probe-audit-plugin-export '+absent),'0','unknown native export');
      same(await sdk('plugin_getapi',absent),null,'unknown SDK symbol');
      return {exports,unknown:null};
    });

  await probe('windows-audit-host-command-id',['plugin_register'],
    'Checks an exact host command ID both from the bridge and from C++.',async (sdk,mode)=>{
      const ref=async (operation,id)=>Number(await reference('probe-audit-command-id '+operation+' '+id));
      const id=mode==='run'?'ReaWebAuditLiteralRun':'ReaWebAuditLiteralCall';
      const exact={id,scope:'host'};
      same(await sdk('plugin_register','command_id_lookup',exact),await ref('lookup',id),'unregistered lookup');
      const command=await sdk('plugin_register','command_id',exact);
      check(command>0,'SDK command created');
      same(await ref('lookup',id),command,'raw identifier preserved');
      same(await ref('create',id),command,'SDK creates or looks up the same ID');
      const foreign=id+'Native';
      const nativeCommand=await ref('create',foreign);
      check(nativeCommand>0&&nativeCommand!==command,'second native ID');
      same(await sdk('plugin_register','command_id_lookup',{id:foreign,scope:'host'}),nativeCommand,'native ID lookup');
      return {created:command,lookup:nativeCommand};
    });

  await probe('windows-audit-utf8-export',['plugin_getapi'],
    'Uses the exact UTF-8 name registered by a native extension.',async sdk=>{
      const ref=step=>reference('probe-audit-utf8-api '+step);
      const name='ReaWebAudit \u6d4b\u8bd5', provider='sdk-audit-callable';
      const present=name=>sdk('plugin_getapi',{name,mode:'present'});
      try {
        same(await ref('export'),'1','C++ registered the exact UTF-8 name');
        same(await present(name),true,'live native export');
        same(await present(name+' '),false,'lookup keeps the exact name');
        same(await ref('publish'),'1','published compatible descriptor');
        const nativeValue=Number(await ref('direct'));
        same(nativeValue,42,'SDK call result');
        same(await sdk('plugin_getapi',{name,mode:'invoke',provider,args:[41]}),{value:nativeValue},'typed native invocation');
        same(await ref('drop'),'0','C++ unregistered the export');
        same(await present(name),false,'removal visible through the bridge');
        return {nativeValue,exactName:true,removed:true};
      } finally { await ref('drop'); await ref('withdraw'); }
    });

  await probe('windows-audit-owned-dotted-export',['plugin_register','plugin_getapi'],
    'Verifies an extension export name with punctuation, exact invocation and document-owned removal.',async sdk=>{
      const ref=step=>reference('probe-audit-dotted-api '+step);
      const name='ReaWebAudit.Public-Call', provider='sdk-audit-callable';
      const found=()=>sdk('plugin_getapi',{name,mode:'present'});
      let live;
      try {
        same(await ref('export'),'1','direct SDK exports punctuated name');
        same(await found(),true,'bridge finds exact C++ name');
        same(await ref('direct'),'42','direct C++ invocation');
        same(await ref('drop'),'0','direct deletion');
        same(await found(),false,'direct deletion visible to bridge');
        same(await ref('publish'),'1','valid provider');
        live=await sdk('plugin_register','API_'+name,{nativeApi:provider});
        check(live?.handle,'bridge registered published export');
        same(await ref('direct'),'42','native lookup and invocation');
        same(await sdk('plugin_getapi',{name,mode:'invoke',provider,args:[41]}),{value:42},'adapter invocation');
        same(await ref('withdraw'),'0','active export retains provider');
        same(await sdk('plugin_register','-API_WrongName',live).then(()=>null,e=>e.code),'INVALID_ARGUMENT','owned symbol check');
        await sdk('plugin_register','-API_'+name,live);
        live=null;
        same(await found(),false,'removal');
        live=await sdk('plugin_register','API_'+name,{nativeApi:provider});
        check(live?.handle,'same symbol can be reused after unregistration');
        await reaper.native.release(live);
        live=null;
        same(await found(),false,'document resource release removes the export');
        same(await ref('withdraw'),'1','provider released');
        return {name,removed:true};
      } finally {
        if(live) await reaper.native.release(live);
        await ref('drop');
        await ref('withdraw');
      }
    });

  await probe('windows-audit-foreign-export-invoke',['plugin_getapi'],
    'Compares an extension-published callable with its exact current native export.',async sdk=>{
      const ref=step=>reference('probe-audit-external-api '+step);
      const query={name:'ReaWebAuditPublicCall',mode:'invoke',provider:'sdk-audit-callable',args:[41]};
      try {
        same(await ref('export'),'1','C++ registers its export');
        same(await ref('publish'),'1','adapter published');
        same(await sdk('plugin_getapi',query),{value:Number(await ref('direct'))},'native export was executed');
        same(await sdk('plugin_getapi',{...query,name:'CountTracks'}).then(()=>null,error=>error.code),
          'NATIVE_UNAVAILABLE','descriptor must match exact address');
        await ref('invalid');
        same(await sdk('plugin_getapi',query).then(()=>null,error=>error.code),'NATIVE_RESULT','invalid provider result rejected');
        same(await ref('drop'),'0','export withdrawn');
        same(await sdk('plugin_getapi',query).then(()=>null,error=>error.code),'NATIVE_UNAVAILABLE','removed symbol cannot be invoked');
        same(await ref('withdraw'),'1','provider released after the synchronous call');
        return {value:42,validated:true,removed:true};
      } finally {await ref('drop');await ref('withdraw');}
    });

  await probe('windows-audit-foreign-export-presence',['plugin_getapi'],
    'Checks the real availability and removal of a native extension export without returning its address.',async sdk=>{
      const ref=step=>reference('probe-mapped-plugin '+step);
      const name='ReaWebAuditAuxiliary';
      const query={name,mode:'present'};
      try {
        same(await ref('drop-export'),'0','native export absent before registration');
        same(await sdk('plugin_getapi',query),false,'bridge matches native absence');
        same(await ref('export'),'1','registered native pointer is available through C++');
        same(await sdk('plugin_getapi',query),true,'bridge reports actual extension export');
        same(await sdk('plugin_getapi',name),null,'untyped symbol is unavailable as a callable SDK name');
        same(await ref('drop-export'),'0','native pointer withdrawn');
        same(await sdk('plugin_getapi',query),false,'absence updates after withdrawal');
        return {registered:true,withdrawn:true};
      } finally { await ref('drop-export'); }
    });

  await probe('windows-audit-published-post-command',['plugin_register'],
    'Checks actual main action notifications and withdrawal of the SDK callback after registration release.',async sdk=>{
      const ref=step=>reference('probe-mapped-plugin '+step);
      const status=async()=> (await ref('status')).trim().split(/\s+/).map(Number);
      let live;
      try {
        same(await ref('direct'),'1','native callback registered');
        const [command]=await status();
        check(command>0,'isolated fixture action exists');
        const run=()=>native('Main_OnCommand',command,0);
        await run();
        same((await status())[1],1,'direct C++ receives the real action notification');
        const removed=Number(await ref('drop-direct'));
        same(await ref('publish'),'1','native provider offered its callback');
        live=await sdk('plugin_register','hookpostcommand',{nativePostCommand:'sdk-audit-post'});
        check(live?.handle,'binding installed an SDK command notification');
        same(await ref('withdraw'),'0','provider is retained while installed');
        await run();
        same((await status())[1],1,'published callback receives the same notification');
        same(await sdk('plugin_register','-hookpostcommand',live),removed,'native return for callback withdrawal');
        live=null;
        await run();
        same((await status())[1],1,'removed callback receives no subsequent notification');
        same(await ref('withdraw'),'1','publisher can withdraw after removal');
        return {command,notifications:1,withdrawn:true};
      } finally {
        if(live) await reaper.native.release(live);
        await ref('drop-direct');
        await ref('withdraw');
      }
    });

  await probe('windows-audit-published-post-command2',['plugin_register'],
    'Matches the extended SDK callback context and releases the retained native provider.',async sdk=>{
      const ref=command=>reference(`probe-audit-post-command2 ${command}`);
      const state=async()=> (await ref('status')).trim().split(/\s+/).map(Number);
      let action='invoke-sdk';
      const invoke=()=>ref(action);
      let handle;
      try {
        same(await ref('direct'),'1','C++ registers the native callback');
        await invoke();
        let raw=await state();
        if(raw[0]===0) {
          action='invoke-window';
          await invoke();
          raw=await state();
        }
        same(raw[0],1,'native callback received the main action');
        const withdrawn=Number(await ref('drop'));
        same(await ref('publish'),'1','offer extended callback');
        handle=await sdk('plugin_register','hookpostcommand2',{nativePostCommand2:'sdk-audit-post2'});
        check(handle?.handle,'bridge subscribes to the extended callback');
        same(await ref('withdraw'),'0','provider retained while registered');
        await invoke();
        same(await state(),raw,'native callback context including project');
        same(await sdk('plugin_register','-hookpostcommand2',handle),withdrawn,'unregister return matches SDK');
        handle=null;
        await invoke();
        same(await state(),raw,'provider receives no further notifications');
        same(await ref('withdraw'),'1','provider withdraws after release');
        return {action,raw,withdrawn:true};
      } finally {
        if(handle) await reaper.native.release(handle).catch(()=>{});
        await ref('drop');
        await ref('withdraw');
      }
    });

  await probe('windows-audit-native-accelerators',['plugin_register'],
    'Compares SDK accelerator registration, shortcut descriptions and teardown.',async sdk=>{
      const probes=[['gaccel','local'],['gaccel_global','global'],['gaccel_globaltext','text']];
      const section=await native('SectionFromUniqueID',0);
      const observations=[];
      for(const [index,[key,id]] of probes.entries()) {
        const ref=step=>reference('probe-audit-accelerator '+step+' '+index);
        const command=Number(await ref('prepare'));
        check(command>0,'native command ID');
        let live;
        try {
          const before=await ref('state');
          check(Number(await ref('direct'))>0,'direct '+key);
          const expected=await ref('state');
          check(expected.includes('SDK audit '),'visible action title for '+key+': '+expected);
          const shortcut=expected.split('|')[1];
          const removed=Number(await ref('drop'));
          same(await ref('state'),before,'direct unregister');
          same(await ref('publish'),'1','publish idle descriptor');
          live=await sdk('plugin_register',key,{nativeAccelerator:'sdk-accel-'+id});
          check(live?.handle,'bridge registers '+key);
          same(await ref('withdraw'),'0','registration retains its descriptor');
          same(await ref('state'),expected,'same host title and shortcut as C++');
          const result=await native('GetActionShortcutDesc',section,command,0,null,128);
          same(result.returnValue,Boolean(shortcut),'shortcut accessibility matches the C++ query');
          if(shortcut) same(result.out.descOut,shortcut,'same shortcut description');
          if(index===2) await reaper.native.release(live);
          else same(await sdk('plugin_register','-gaccel',live),removed,'SDK unregister status');
          live=null;
          same(await ref('state'),before,'name and shortcut restored after cleanup');
          same(await ref('withdraw'),'1','provider is released');
          observations.push({key,expected});
        } finally {
          if(live) await reaper.native.release(live).catch(()=>{});
          await ref('drop');
          await ref('withdraw');
        }
      }
      return observations;
    });

  await probe('windows-audit-published-toggle-action',['plugin_register'],
    'Compares registered toggle state, provider lifetime and removal against the raw SDK.',async sdk=>{
      const ref=action=>reference('probe-audit-toggle-action '+action);
      const id=Number(await ref('prepare'));
      check(id>0,'a real extension action');
      const get=()=>native('GetToggleCommandStateEx',0,id);
      let live;
      try {
        same(await get(),-1,'before callback registration');
        check(Number(await ref('direct'))>0,'direct callback registration');
        const expected=[Number(await ref('off')),Number(await ref('on'))];
        same(expected,[0,1],'direct SDK observes both toggle states');
        const removed=Number(await ref('drop'));
        same(await get(),-1,'native removal');
        same(await ref('publish'),'1','native descriptor is published');
        live=await sdk('plugin_register','toggleaction',{nativeToggleAction:'sdk-audit-toggle'});
        check(live?.handle,'owned bridge registration');
        same(await ref('withdraw'),'0','bridge retains callback');
        same(await sdk('plugin_register','toggleaction',{nativeToggleAction:'sdk-audit-toggle'})
          .then(()=>null,error=>error.code),'REGISTRATION_BUSY','one active registration per callback');
        const actual=[];
        for(const mode of ['off','on']) {
          await ref(mode);
          actual.push(await get());
        }
        same(actual,expected,'same SDK toggle states');
        same(await sdk('plugin_register','-toggleaction',live),removed,'SDK removal result');
        live=null;
        same(await get(),-1,'no callback state after removal');
        same(await ref('withdraw'),'1','callback can be withdrawn after release');
        return {id,states:actual,removed:true};
      } finally {
        if(live) await reaper.native.release(live).catch(()=>{});
        await ref('drop');
        await ref('withdraw');
      }
    });

  await probe('windows-audit-published-action-hook2',['plugin_register'],
    'Compares the native extended pre-action hook and its consumption behavior.',async sdk=>{
      const ref=action=>reference('probe-audit-action-hook2 '+action);
      const status=async()=>(await ref('status')).trim().split(/\s+/).map(Number);
      const original=await native('GetCursorPosition');
      const invoke=async()=>{
        await native('SetEditCurPos',1,false,false);
        await ref('invoke');
        return native('GetCursorPosition');
      };
      let live;
      try {
        same(await invoke(),0,'SDK action positive control');
        check(Number(await ref('direct'))>0,'C++ hook registration');
        same(await invoke(),1,'native hook consumes the action');
        const expected=await status();
        same(expected.slice(0,2),[1,0],'main section context');
        await ref('allow');
        same(await invoke(),0,'false return permits action');
        const dropped=Number(await ref('drop'));
        same(await ref('publish'),'1','published hook');
        live=await sdk('plugin_register','hookcommand2',{nativeActionHook2:'sdk-audit-action2'});
        check(live?.handle,'bridge holds registered hook');
        same(await ref('withdraw'),'0','provider is retained until unregister');
        same(await invoke(),1,'bridge hook consumes the action');
        same(await status(),expected,'same section, value and window context');
        await ref('allow');
        same(await invoke(),0,'bridge false allows action');
        same(await sdk('plugin_register','-hookcommand2',live),dropped,'native return on removal');
        live=null;
        const removed=await status();
        same(await invoke(),0,'action runs after removal');
        same(await status(),removed,'no removed callback is invoked');
        same(await ref('withdraw'),'1','registration releases its provider');
        return {expected,removed:true};
      } finally {
        if(live) await reaper.native.release(live).catch(()=>{});
        await ref('drop');
        await ref('withdraw');
        await native('SetEditCurPos',original,false,false);
      }
    });

  await probe('windows-audit-published-action-hook',['plugin_register'],
    'Compares native action consumption, pass-through and teardown.',async sdk=>{
      const ref=action=>reference('probe-audit-action-hook '+action);
      const cursor=()=>native('GetCursorPosition');
      const original=await cursor();
      const action=async()=>{
        await native('SetEditCurPos',1,false,false);
        await native('Main_OnCommand',40042,0);
        return cursor();
      };
      let live;
      try {
        same(await action(),0,'positive control, native action moves cursor to the project start');
        check(Number(await ref('direct'))>0,'C++ installs a pre-action hook');
        same(await action(),1,'C++ true suppresses the host action');
        check(Number(await ref('allow'))>0,'C++ hook saw the action');
        same(await action(),0,'C++ false leaves the action enabled');
        const dropped=Number(await ref('drop'));
        same(await ref('publish'),'1','extension publishes the hook');
        live=await sdk('plugin_register','hookcommand',{nativeActionHook:'sdk-audit-action'});
        check(live?.handle,'bridged hook registered');
        same(await ref('withdraw'),'0','provider is retained');
        same(await action(),1,'bridged true suppresses the host action');
        check(Number(await ref('allow'))>0,'bridged hook saw the action');
        same(await action(),0,'bridged false leaves the action enabled');
        same(await sdk('plugin_register','-hookcommand',live),dropped,'SDK removal return code');
        live=null;
        const after=await ref('status');
        same(await action(),0,'normal dispatch resumes');
        same(await ref('status'),after,'removed hook receives no action');
        same(await ref('withdraw'),'1','provider can withdraw after removal');
        return {consumed:true,allowed:true,removed:true};
      } finally {
        if(live) await reaper.native.release(live).catch(()=>{});
        await ref('drop');
        await ref('withdraw');
        await native('SetEditCurPos',original,false,false);
      }
    });

  await probe('windows-audit-published-timer',['plugin_register'],
    'Verifies actual SDK timer callbacks, duplicate protection and clean removal.',async sdk=>{
      const ref=action=>reference('probe-audit-native-timer '+action);
      const ticks=async()=>Number(await ref('status'));
      const delay=()=>new Promise(resolve=>setTimeout(resolve,220));
      let live;
      try {
        check(Number(await ref('direct'))>0,'C++ installs a real timer');
        await until(ticks,count=>count>=2,'C++ timer ticks');
        const removed=Number(await ref('drop'));
        const stopped=await ticks();
        await delay();
        same(await ticks(),stopped,'C++ timer stops after removal');
        same(await ref('publish'),'1','native timer provider published');
        live=await sdk('plugin_register','timer',{nativeTimer:'sdk-audit-timer'});
        check(live?.handle,'timer registered through the bridge');
        same(await ref('withdraw'),'0','provider held while timer is registered');
        const duplicate=await sdk('plugin_register','timer',{nativeTimer:'sdk-audit-timer'}).then(()=>null,error=>error.code);
        same(duplicate,'REGISTRATION_BUSY','callback cannot be registered twice');
        const active=await until(ticks,count=>count>=2,'bridged timer ticks');
        same(await sdk('plugin_register','-timer',live),removed,'removal result matches C++');
        live=null;
        const last=await ticks();
        await delay();
        same(await ticks(),last,'registered timer stops');
        same(await ref('withdraw'),'1','provider may withdraw after removal');
        return {nativeTicks:stopped,bridgeTicks:active,removed,stopped:true};
      } finally {
        if(live) await reaper.native.release(live).catch(()=>{});
        await ref('drop');
        await ref('withdraw');
      }
    });

  await probe('windows-audit-project-switch-config',['projectconfig_var_addr'],
    'Reads the actual grid, auto-crossfade and metronome switches before and after the C++ SDK changes them.',async sdk=>{
      const names=['projshowgrid','autoxfade','projmetroen'];
      const ref=async action=>(await reference(`probe-audit-project-switches ${action}`)).trim().split(/\s+/).map(Number);
      const read=async()=>{
        const values=[];
        for(const name of names) {
          const field=await native('projectconfig_var_getoffs',name,null);
          check(field.returnValue>=0 && field.out.szOut===4,'SDK confirms the native field width');
          values.push(await sdk('projectconfig_var_addr',0,field.returnValue));
        }
        return values;
      };
      const before=await ref('status');
      same(await read(),before,'native initial project switches');
      try {
        const after=await ref('seed');
        same(after,before.map(value=>value^1),'actual C++ flags toggled');
        same(await read(),after,'bridge reads modified live flags');
        return {names,before,after};
      } finally { await ref('restore'); }
    });

  await probe('windows-audit-project-record-tempo-config',['projectconfig_var_addr'],
    'Reads the SDK project recording and tempo-envelope settings by verified offset.',async sdk=>{
      const expected=(await reference('probe-audit-project-extra')).trim().split(/\s+/).map(Number);
      const observed=[];
      for(const name of ['projrecmode','tempoenvtimelock']) {
        const field=await native('projectconfig_var_getoffs',name,null);
        check(field.returnValue>0&&field.out.szOut===4,'SDK project setting '+name);
        const value=await sdk('projectconfig_var_addr',0,field.returnValue);
        observed.push(field.returnValue,field.out.szOut,value);
      }
      same(observed,expected,'typed values match the raw pointers');
      return {observed};
    });

  await probe('windows-audit-project-additional-fields',['projectconfig_var_addr'],
    'Reads additional project integer settings at native verified offsets.',async sdk=>{
      const expected=(await reference('probe-audit-project-additional-fields')).trim().split(/\s+/).map(Number);
      const observed=[];
      for(const [i,name] of ['projgroupover','tempoenvmin','tempoenvmax'].entries()){
        const [offset,bytes,value]=expected.slice(i*3,i*3+3);
        if(!offset) continue;
        const field=await native('projectconfig_var_getoffs',name,null);
        same([field.returnValue,field.out.szOut],[offset,bytes],'SDK project field layout');
        same(await sdk('projectconfig_var_addr',0,offset),value,'actual native value of '+name);
        observed.push({name,value});
      }
      check(observed.length>0,'host exports at least one additional project typed field');
      return observed;
    });

  await probe('windows-audit-project-editing-fields',['projectconfig_var_addr'],
    'Reads SDK project editing modes by validated width and offset.',async sdk=>{
      const expected=(await reference('probe-audit-project-editing-fields')).trim().split(/\s+/).map(Number);
      const checked=[];
      for(const [index,name] of ['projripedit','projtakelane','projgroupsel'].entries()){
        const [offset,bytes,value]=expected.slice(index*3,index*3+3);
        if(!offset) continue;
        const found=await native('projectconfig_var_getoffs',name,null);
        same([found.returnValue,found.out.szOut],[offset,bytes],'native field definition for '+name);
        same(await sdk('projectconfig_var_addr',0,offset),value,'actual C++ value for '+name);
        checked.push({name,value});
      }
      check(checked.length>=2,'multiple host project fields were read');
      return checked;
    });

  await probe('windows-audit-project-zero-sample-rate',['projectconfig_var_addr'],
    'Checks whether zero is stored or normalized according to the native project setter.',async sdk=>{
      const ref=async step=>(await reference('probe-audit-project-sample-rate '+step)).trim().split(/\s+/).map(Number);
      const initial=await ref('read');
      check(initial.length===4&&initial[0]>0,'project sample rate field');
      try {
        await ref('96000');
        const expected=await ref('0');
        await ref('96000');
        same(await sdk('projectconfig_var_addr',0,{offset:initial[0],value:0}),expected[1],'SDK zero rate result');
        same(await ref('read'),expected,'same native values after zero');
        same(expected[3],initial[3],'use flag retained');
        return {stored:expected[1],rate:expected[2],use:expected[3]};
      } finally { await native('GetSetProjectInfo',0,'PROJECT_SRATE',initial[1],true); }
    });

  await probe('windows-audit-project-sample-rate-write',['projectconfig_var_addr'],
    'Compares the project sample rate write and verifies that the use flag is preserved.',async sdk=>{
      const ref=async step=>(await reference('probe-audit-project-sample-rate '+step)).trim().split(/\s+/).map(Number);
      const original=await ref('read');
      const [offset,previous]=original;
      check(offset>0&&Number.isInteger(previous),'native configuration offset');
      try {
        const expected=await ref('96000');
        same(expected.slice(1,3),[96000,96000],'native raw and public readback');
        await ref('48000');
        same(await sdk('projectconfig_var_addr',0,{offset,value:96000}),96000,'new field value');
        same(await ref('read'),expected,'matching host state');
        same(expected[3],original[3],'sample rate use flag unchanged');
        return {offset,rate:expected[1],enabled:expected[3]};
      } finally {
        await native('GetSetProjectInfo',0,'PROJECT_SRATE',previous,true);
      }
    });

  await probe('windows-audit-project-grid-write',['projectconfig_var_addr'],
    'Compares typed grid writes with native pointer and grid API readback.',async sdk=>{
      const ref=async step=>(await reference('probe-audit-project-grid-write '+step)).trim().split(/\s+/).map(Number);
      const original=await ref('status');
      const [offset,previous,sdkDivision]=original;
      check(offset>0&&previous>0,'live native grid field');
      same(previous,sdkDivision*4,'native raw grid units are quarter notes');
      const value=previous===1?2:1;
      try {
        const expected=await ref(String(value/4));
        same(expected[1],value,'C++ changes the actual field');
        await ref(String(sdkDivision));
        same(await sdk('projectconfig_var_addr',0,{offset,value}),value,'managed setter returns the actual division');
        same(await ref('status'),expected,'raw division, swing and flags match C++');
        same(await sdk('projectconfig_var_addr',0,offset),value,'existing typed read sees the change');
        return {previous,value,swing:expected[3],flags:expected[5]};
      } finally { await ref(String(sdkDivision)); }
    });

  await probe('windows-audit-project-grid-fields',['projectconfig_var_addr'],
    'Matches typed project grid, sample-rate and selection-lock values against actual SDK pointers.',async sdk=>{
      const expected=(await reference('probe-audit-project-grid')).trim().split(/\s+/).map(Number);
      const observed=[];
      for(const name of ['projgriddiv','projsrate','projgridframe','projgridmin','projsellock']) {
        const field=await native('projectconfig_var_getoffs',name,null);
        check(field.returnValue>0&&field.out.szOut===(name==='projgriddiv'?8:4),'typed SDK project setting '+name);
        observed.push(field.returnValue,field.out.szOut,await sdk('projectconfig_var_addr',0,field.returnValue));
      }
      same(observed,expected,'raw offsets, widths and values match');
      return {division:observed[2],sampleRate:observed[5],fields:5};
    });

  await probe('windows-audit-project-typed-scalars',['projectconfig_var_addr'],
    'Compares typed offsets and nonzero time and measure project values with direct C++ storage.',async sdk=>{
      const ref=op=>reference('probe-project-scalars '+op).then(text=>text.trim().split(/\s+/).map(Number));
      try {
        const expected=await ref('seed');
        same(expected.slice(2),[3.25,7],'distinct values written by C++ in the isolated project');
        const values=[];
        for(const name of ['projtimemode','projtimemode2','projtimeoffs','projmeasoffs']) {
          const offset=await native('projectconfig_var_getoffs',name,null);
          check(offset.returnValue>=0,'native offset returned');
          values.push(await sdk('projectconfig_var_addr',0,offset.returnValue));
        }
        same(values,expected,'typed configuration fields match the native object');
        return {values};
      } finally { await ref('restore'); }
    });

  await probe('windows-audit-sdk-plugin-filters-all',['plugin_getFilterList'],
      'Matches every label and wildcard in the native double-NUL filter list, including order.',async sdk=>{
        const expected=(await reference('probe-audit-plugin-filters all')).split(' ').map(Number);
        const filters=await sdk('plugin_getFilterList');
        check(Array.isArray(filters) && filters.length>=2 && filters.length%2===0,'native filter pairs');
        const wildcard='*.wav';
        check(filters.some((entry,index)=>index%2===1 && entry.toLowerCase().includes(wildcard)),
          'active SDK wildcard '+wildcard);
        const digest=hashBytes(bytesFor(filters.join('\0')+'\0'));
        same([filters.length,digest],expected,'C++ filter list');
        return {entries:filters.length,digest,wildcard};
      });

  await probe('windows-audit-sdk-project-filters',['plugin_getImportableProjectFilterList'],
    'Compares the project import filter count and ordered bytes with the C++ double-NUL list.',async sdk=>{
      const filters=await sdk('plugin_getImportableProjectFilterList');
      check(Array.isArray(filters) && filters.length>=2 && filters.length%2===0,'host project filters');
      const digest=hashBytes(bytesFor(filters.join('\0')+'\0'));
      const expected=(await reference('probe-audit-plugin-filters projects')).split(' ').map(Number);
      same([filters.length,digest],expected,'native project filter list');
      const patterns=filters.filter((_,index)=>index%2===1);
      check(patterns.some(pattern=>pattern.includes('*.')),'installed project pattern');
      return {entries:filters.length,digest,patterns};
    });

  await probe('windows-audit-sdk-register-surface',['plugin_register'],
    'Verifies a registered surface receives an actual host notification and detaches by its managed parameter.',async sdk=>{
      let surface=await sdk('plugin_register','csurf_inst','stats');
      check(surface,'managed C++ control surface');
      const read=async()=>(await reaper.native.read(surface)).volume;
      try {
        const before=await read();
        await native('CSurf_SetSurfaceVolume',track,.3125,null);
        const after=await read();
        same([after.count-before.count,after.value],[1,.3125],'one real SDK surface volume notification');
        const status=await sdk('plugin_register','-csurf_inst',surface);
        const stale=await read().then(()=>null,e=>e.code);
        surface=null;
        same(stale,'INVALID_HANDLE','detached surface');
        return {notifications:after.count-before.count,volume:after.value,status,stale};
      } finally { if(surface) await reaper.native.release(surface); }
    });

  for (const [api,kind] of [['relative_fn','relativepath'],['resolve_fn','resolvepath'],['resolve_fn2','resolvepath2']]) {
    await probe('windows-audit-sdk-'+kind,[api],
      'Matches SDK path resolution or relativization including short buffers and applicable search arguments.',async sdk=>{
        const rows=[];
        const inputs=[[0,'source.wav',4096],[0,'source.wav',8],[2,'missing-sdk-media.wav',4096]];
        if(api==='resolve_fn2') inputs.push([1,'source.wav',4096]);
        for (const [variant,file,capacity] of inputs) {
          const path=variant===1?file:directory.replace(/\\/g,'/')+'/'+file;
          const value=await withTextBuffer(capacity,buffer=>auditValue(kind,variant,capacity,file,
            ()=>sdk(api,path,buffer,capacity,...(api==='resolve_fn2'?[variant===1?'App':null]:[])),'out',false));
          check(value.bytes>0 && (capacity===8 ? value.bytes<=7 : value.text.endsWith(file)), 'actual SDK path');
          rows.push({variant,capacity,bytes:value.bytes,file,value:value.text});
        }
        return rows;
      });
  }

  await probe('windows-audit-sdk-resolve-scoped',['resolve_fn','resolve_fn2'],
    'Validates the complete authorized entry path before returning a short native output and preserves rejected buffers.',async sdk=>{
      const rows=[];
      const failures=[];
      const path='source.wav';
      for (const api of ['resolve_fn','resolve_fn2']) {
        const suffix=api==='resolve_fn2'?[null]:[];
        const result=(await sdk(api,path,null,4096,...suffix)).out.out;
        same(result.replace(/\\/g,'/'),directory.replace(/\\/g,'/')+'/'+path,'full authorized path');
        let short;
        try {
          short=await withTextBuffer(8,async buffer=>{
            const {out}=await sdk(api,path,buffer,8,...suffix);
            same(out.out,result.slice(0,7),'prefix of the validated path');
            return {status:1,text:out.out,bytes:bytesFor(out.out).length};
          });
        } catch(error) {
          failures.push({api,code:error.code,message:error.message});
          continue;
        }
        const guard=await native('realloc_cmd_register_buf',[15,42],8);
        try {
          const outside=await sdk(api,'../outside.wav',guard,8,...suffix).then(()=>false,()=>true);
          check(outside,'outside entry path denied');
          if(api==='resolve_fn2') same(await sdk(api,path,guard,8,'App').then(()=>null,e=>e.code),
            'PERMISSION_DENIED','host-only search directory');
          same(await native('method',guard,'ReadBytes',0,2),[15,42],'rejected calls preserve output');
          rows.push({api,full:bytesFor(result).length,short:short.bytes,outside});
        } finally { await native('realloc_cmd_clear',guard); }
      }
      check(!failures.length,'short path output '+JSON.stringify(failures));
      return rows;
    });

  await probe('windows-audit-sdk-render-pattern',['ResolveRenderPattern'],
    'Matches native sizing and complete NUL-delimited render filenames with an optional output path.',async sdk=>{
      const rows=[];
      for(const withPath of [0,1]) {
        const path=withPath?directory:null;
        const args=[0,path,'probe-$project'];
        const size=await sdk('ResolveRenderPattern',...args,null,0);
        const [needed]= (await reference(`probe-audit-render-pattern 0 ${withPath}`)).split(' ').map(Number);
        same(size.returnValue,needed,'C++ sizing query');
        check(needed>4 && needed<8192,'usable buffer size');
        for(const capacity of [Math.max(4096,needed+1),needed+1]) {
          const result=await sdk('ResolveRenderPattern',...args,null,capacity);
          const targets=result.out.targets;
          check(Array.isArray(targets),'render targets array '+JSON.stringify(result));
          if(capacity>=4096) check(targets.length && targets.every(text=>text.split(/[\\/]/).at(-1).startsWith('probe-')),
            'expanded render target filenames '+JSON.stringify({withPath,capacity,targets}));
          const digest=hashBytes(bytesFor(targets.join('\0')+'\0'));
          const expected=(await reference(`probe-audit-render-pattern ${capacity} ${withPath}`)).split(' ').map(Number);
          same([result.returnValue,digest],expected,'native render target contents');
          rows.push({withPath,needed,capacity,targets,digest});
        }
      }
      return rows;
    });

  await probe('windows-audit-sdk-wildcard-current',['ResolveWildcards'],
    'Uses the live stopped project cursor with timePosition=-1 and checks native truncation.',async sdk=>{
      const prior=await native('GetCursorPosition');
      try {
        await native('SetEditCurPos',6,false,false);
        const rows=[];
        for(const capacity of [256,6]) {
          const value=await withTextBuffer(capacity,buffer=>auditValue('wildcards',0,capacity,null,
            ()=>sdk('ResolveWildcards',0,-1,'R:$region',buffer,capacity),'resolvedStringNeedBig',false));
          same(value.text,capacity===6?'R:SDK':'R:SDK fixture region','actual current-position wildcard');
          rows.push({capacity,resolved:value.text});
        }
        return rows;
      } finally { await native('SetEditCurPos',prior,false,false); }
    });

  await probe('windows-audit-sdk-screenset-state',[
    'screenset_register','screenset_registerNew','screenset_unregister','screenset_unregisterByParam'],
    'Saves and loads actual REAPER window sets, compares a native callback, and proves both removal modes.',async (sdk,mode)=>{
      const id='audit-state-'+mode;
      const control=step=>reference('probe-audit-screenset '+step).then(text=>text.split(' ').map(Number));
      const save=()=>native('Main_OnCommand',40474,0);
      const load=()=>native('Main_OnCommand',40454,0);
      const stale=token=>reaper.native.read(token).then(()=>null,e=>e.code);
      let live;
      try {
        same(await control('install'),[41,0,0,1],'native callback installed');
        const legacy=await sdk('screenset_register',id,'state',[2,52,254]);
        live=legacy.out.param;
        check(live,'legacy registration uses the host state callback');
        await save();
        const saved=await until(()=>control('read'),state=>state[1]>0,'actual native window-set save');
        same(await control('change'),[99,saved[1],0,1],'change current native control byte');
        await sdk('screenset_unregister',id);
        same(await stale(live),'INVALID_HANDLE','unregistered by name');
        live=null;
        live=(await sdk('screenset_registerNew',id,'state',[77])).out.param;
        same(await reaper.native.read(live),[77],'initial bridge payload');
        await load();
        const restored=await until(()=>control('read'),state=>state[2]>0,'actual native window-set load');
        same(restored[0],41,'native callback restored its saved byte');
        same(await reaper.native.read(live),[2,52,254],'host restores legacy payload into typed registration');
        await sdk('screenset_unregisterByParam',live);
        same(await stale(live),'INVALID_HANDLE','unregistered by parameter');
        live=null;
        await save();
        await until(()=>control('read'),state=>state[1]>saved[1],'native save after unregister');
        live=(await native('screenset_registerNew',id,'state',[88])).out.param;
        await load();
        await until(()=>control('read'),state=>state[2]>restored[2],'native load after unregister');
        same(await reaper.native.read(live),[88],'removed payload absent from the next set');
        return {nativeSaved:41,nativeRestored:restored[0],bridgeRestored:[2,52,254],removedPayloadAbsent:true};
      } finally {
        if(live) await reaper.native.release(live);
        await control('remove');
      }
    });

  for(const [label,api] of [['windows-audit-published-screenset','screenset_registerNew'],
    ['windows-audit-published-screenset-legacy','screenset_register']])
  await probe(label,[api],
    'Compares actual screenset saves and loads through a native provider and verifies removal.',async (sdk,mode)=>{
      const ref=step=>reference('probe-audit-screenset '+step).then(text=>text.split(' ').map(Number));
      const save=()=>native('Main_OnCommand',40474,0), load=()=>native('Main_OnCommand',40454,0);
      let live;
      try {
        same(await ref('install'),[41,0,0,1],'direct native callback active');
        await save();
        await until(()=>ref('read'),s=>s[1]>0,'C++ callback saved a real window set');
        await ref('change');
        await load();
        const direct=await until(()=>ref('read'),s=>s[2]>0,'C++ callback loaded the saved window set');
        same(direct[0],41,'C++ restored original state');
        await ref('remove');
        same(await ref('publish'),[1],'callback and userdata published');
        const result=await sdk(api,'audit-published-'+mode,{nativeScreenset:'sdk-audit-screenset'},null);
        live=result.out.param;
        check(live?.handle,'real screenset registration');
        same(await ref('withdraw'),[0],'provider retained through registration');
        await save();
        await until(()=>ref('read'),s=>s[1]>0,'published provider receives SDK save');
        await ref('change');
        await load();
        const restored=await until(()=>ref('read'),s=>s[2]>0,'published provider receives SDK load');
        same(restored[0],direct[0],'SDK callback restored the same state');
        await native('screenset_unregisterByParam',live);
        live=null;
        same(await ref('withdraw'),[1],'unregister releases provider');
        const old=await ref('read');
        await save();
        await load();
        same(await ref('read'),old,'removed callback receives no more host events');
        return {nativeValue:direct[0],bridgeValue:restored[0],removed:true};
      } finally {
        if(live) await reaper.native.release(live);
        await ref('remove');
        await ref('withdraw');
      }
    });

  await probe('windows-audit-evidence-theme-layout-modes',['ThemeLayout_GetLayout'],
    'Checks global, enumeration, current layout, description, and bounds against the native SDK.',async sdk=>{
      const rows=[];
      for(const [section,index,size] of [['seclist',1,256],['global',-1,256],['trans',-1,256],['trans',-2,256],
        ['trans',-2,6],['trans',1,256],['seclist',99999,256]]) {
        const value=await withTextBuffer(size,buffer=>auditValue('themelayout',0,size,section+':'+index,
          ()=>sdk('ThemeLayout_GetLayout',section,index,buffer,size),'nameOut',true));
        rows.push({section,index,size,status:value.status,text:value.text});
      }
      check(rows.some(row=>row.section==='seclist' && row.index===1 && row.status && row.text),'real section enumeration');
      same(rows.at(-1).status,0,'no layout at out-of-range index');
      return rows;
    });

  await probe('windows-audit-evidence-theme-layout-overrides',['ThemeLayout_GetLayout'],
    'Compares current layout names with nonempty global and transport overrides.',async sdk=>{
      const get=async(section,index)=>(await native('ThemeLayout_GetLayout',section,index,null,256)).out.nameOut;
      const name=await get('trans',1);
      if(!name) blocked('No named transport layout is loaded.');
      const previousGlobal=await get('global',-1);
      const previousTransport=await get('trans',-1);
      const rows=[];
      try {
        for(const section of ['global','trans']) {
          check(await native('ThemeLayout_SetLayout',section,name),'set layout for '+section);
          const value=await withTextBuffer(256,buffer=>auditValue('themelayout',0,256,section+':-1',
            ()=>sdk('ThemeLayout_GetLayout',section,-1,buffer,256),'nameOut',true));
          same([value.status,value.text],[1,name],'actual configured layout');
          rows.push({section,layout:value.text});
        }
        return rows;
      } finally {
        await native('ThemeLayout_SetLayout','global',previousGlobal??'');
        await native('ThemeLayout_SetLayout','trans',previousTransport??'');
      }
    });

  const fxSpecs=[
    ['FormatParamValue','bufOut',()=>[0,.375]],
    ['FormatParamValueNormalized','bufOut',()=>[0,.375]],
    ['GetFormattedParamValue','bufOut',()=>[0]],
    ['GetFXName','bufOut',()=>[]],
    ['GetNamedConfigParm','bufOutNeedBig',key=>[key]],
    ['GetParamIdent','bufOut',()=>[0]],
    ['GetParamName','bufOut',()=>[0]],
    ['GetPreset','presetnameOut',()=>[]],
    ['GetUserPresetFilename','fnOut',()=>[]],
  ];
  for (const [kind,prefix,owner] of [['takefx','TakeFX_',take],['trackfx','TrackFX_',target]]) {
    const trackFX=kind==='trackfx';
    const withIndexedFx=async(plugin,verify)=>{
      const add=(name,record=false)=>native(prefix+'AddByName',owner,name,...(trackFX?[record,-1]:[-1]));
      let container=-1,input=-1,loose=-1;
      try {
        container=await add('Container');
        loose=await add(plugin);
        if(container<0 || loose<=container) blocked('The isolated host did not load the container and '+plugin+'.');
        const count=await native(prefix+'GetCount',owner);
        await native(trackFX?'TrackFX_CopyToTrack':'TakeFX_CopyToTake',
          owner,loose,owner,0x2000000+container+1+count+1,true);
        if(await native(prefix+'GetCount',owner)===count-1) loose=-1;
        const config=await native(prefix+'GetNamedConfigParm',owner,container,'container_item.0',null,256);
        check(config.returnValue,'native container exposes its child');
        const child=Number(config.out.bufOutNeedBig);
        check(Number.isInteger(child) && child>=0x2000000,'valid container FX address');
        const modes=[['container',child]];
        if(trackFX) {
          const rec=await add(plugin,true);
          check(rec>=0,'real input-chain '+plugin);
          input=rec|0x1000000;
          modes.push(['input-chain',input]);
        }
        return await verify(container,child,modes);
      } finally {
        if(input>=0) await native(prefix+'Delete',owner,input);
        if(loose>=0) await native(prefix+'Delete',owner,loose);
        if(container>=0) await native(prefix+'Delete',owner,container);
      }
    };

    const named=prefix+'GetNamedConfigParm';
    await probe('windows-audit-evidence-'+kind+'-container-keys',[named],
      'Verifies the SDK container hierarchy keys on the actual parent and child.',async sdk=>
        withIndexedFx('ReaEQ',async(container,child)=>{
          const size=256;
          const rows=[];
          for(const [index,key,expected] of [[container,'container_count',1],[container,'container_item.0',child],
            [child,'parent_container',container]]) {
            const result=await withTextBuffer(size,buffer=>auditValue(kind,0,size,
              'GetNamedConfigParm:'+index+':0:'+key,()=>sdk(named,owner,index,key,buffer,size),'bufOutNeedBig',true));
            same([result.status,Number(result.text)],[1,expected],'SDK hierarchy key '+key);
            rows.push({key,actual:Number(result.text)});
          }
          return rows;
        }));

    const section=prefix+'GetParamSectionName';
    await probe('windows-audit-evidence-'+kind+'-section-index-modes',[section],
      'Compares a named VST3 parameter section through container and input-chain indices.',async sdk=>
        withIndexedFx('VST3: ReaJSFX',async(_container,_child,modes)=>{
          const size=512;
          const rows=[];
          for(const [role,index] of modes) {
            const [position,bytes,digest]=(await reference('probe-audit-sdk-values '+kind+' 0 '+size+
              ' GetParamSectionName:'+index+':-1:-')).trim().split(/\s+/).map(Number);
            if(!position || !bytes) blocked('The native SDK produced no populated ReaJSFX section in '+role+'.');
            const parameter=position-1;
            const result=await withTextBuffer(size,buffer=>auditValue(kind,0,size,
              'GetParamSectionName:'+index+':'+parameter+':-',()=>sdk(section,owner,index,parameter,buffer,size),'bufOut',false));
            same([result.bytes,hashBytes(bytesFor(result.text))],[bytes,digest],'actual named VST3 section');
            rows.push({role,parameter,text:result.text});
          }
          return rows;
        }));

    const indexModes=fxSpecs.map(([method])=>prefix+method);
    indexModes.push(prefix+'GetFloatingWindow');
    await probe('windows-audit-evidence-'+kind+'-index-modes',indexModes,
      'Compares container FX and track input FX against the C++ SDK, including their actual floating windows.',async sdk=>
        withIndexedFx('ReaEQ',async(_container,_child,modes)=>{
          const methods={};
          for(const [method,field,argsFor] of fxSpecs) {
            const api=prefix+method;
            try {
              const observed=[];
              for(const [role,index] of modes) {
                if(method==='GetPreset')
                  check(await native(prefix+'SetPresetByIndex',owner,index,1),'real preset selected in '+role);
                const capacity=1024;
                const key='fx_name';
                const result=await withTextBuffer(capacity,buffer=>auditValue(kind,0,capacity,
                  method+':'+index+':0:'+key,()=>sdk(api,owner,index,...argsFor(key),buffer,capacity),
                  field,method!=='GetUserPresetFilename'));
                check(result.status && result.bytes>0,'positive SDK output in '+role);
                if(method==='GetFXName' || method==='GetNamedConfigParm') check(/reaeq/i.test(result.text),'native ReaEQ');
                if(method==='GetUserPresetFilename') check(/\.ini$/i.test(result.text),'native preset path');
                observed.push({role,bytes:result.bytes});
              }
              methods[api]={pass:true,observed};
            } catch(error) {
              methods[api]={pass:false,error:String(error)};
            }
          }
          const api=prefix+'GetFloatingWindow';
          try {
            const observed=[];
            for(const [role,index] of modes) {
              const raw=()=>reference('probe-audit-sdk-values '+kind+' 0 128 GetFloatingWindow:'+index+':0:-');
              await native(prefix+'Show',owner,index,3);
              try {
                same(await until(raw,value=>value==='1','actual native floating FX in '+role),'1','native HWND');
                check(handle(await sdk(api,owner,index)),'bridge identifies native floating FX in '+role);
              } finally {await native(prefix+'Show',owner,index,2);}
              same(await until(raw,value=>value==='0','native FX closes in '+role),'0','native closed HWND');
              same(await sdk(api,owner,index),null,'bridge reports closed FX');
              observed.push({role,opened:true,closed:true});
            }
            methods[api]={pass:true,observed};
          } catch(error) {
            methods[api]={pass:false,error:String(error)};
          }
          check(Object.values(methods).some(result=>result.pass),'at least one FX mode has native evidence');
          return methods;
        }));

    const add=()=>native(prefix+'AddByName',owner,'ReaEQ',...(kind==='trackfx'?[false,-1]:[-1]));
    for(const [method,key,argumentsFor] of fxSpecs) {
      const api=prefix+method;
      await probe('windows-audit-sdk-'+kind+'-'+method,[api],
        'Compares the installed ReaEQ value, status and bounded output bytes with the C++ SDK.',async sdk=>{
        const index=await add();
        check(index>=0,'installed ReaEQ');
        const read=(size,option='fx_name')=>withTextBuffer(size,buffer=>auditValue(kind,0,size,
          method+':'+index+':0:'+option,()=>sdk(api,owner,index,...argumentsFor(option),buffer,size),
          key,method!=='GetUserPresetFilename'));
        try {
          if(method==='GetPreset') check(await native(prefix+'SetPresetByIndex',owner,index,1),'selected real preset');
          const full=await read(1024);
          if(!full.status || !full.bytes) blocked('Installed ReaEQ did not expose a nonempty '+method+' to the C++ SDK.');
          const short=await read(6);
          check(short.bytes<=5,'bounded SDK text');
          if(method==='GetFXName' || method==='GetNamedConfigParm') check(/reaeq/i.test(full.text),'actual installed FX name');
          if(method==='GetUserPresetFilename') check(/\.ini$/i.test(full.text),'actual host user-preset path');
          if(method==='GetNamedConfigParm') {
            const absent=await read(64,'reaw_mutually_absent_cfg');
            same([absent.status,absent.text],[0,''],'nonexistent configuration key');
          }
          return {value:full.text,short:short.text,bytes:full.bytes,shortBytes:short.bytes};
        } finally { await native(prefix+'Delete',owner,index); }
      });
    }
    await probe('windows-audit-sdk-'+kind+'-window',[prefix+'GetFloatingWindow'],
      'Compares the actual floating ReaEQ HWND with C++ and verifies the handle expires when closed.',async sdk=>{
        const index=await add();
        check(index>=0,'installed ReaEQ');
        const ref=()=>reference('probe-audit-sdk-values '+kind+' 0 1 GetFloatingWindow:'+index+':0:-');
        try {
          same(await ref(),'0','native window absent before floating');
          await native(prefix+'Show',owner,index,3);
          await until(ref,v=>v==='1','native live ReaEQ window');
          const shown=await sdk(prefix+'GetFloatingWindow',owner,index);
          check(handle(shown),'validated floating window handle');
          await native(prefix+'Show',owner,index,2);
          await until(ref,v=>v==='0','native floating window closed');
          same(await sdk(prefix+'GetFloatingWindow',owner,index),null,'SDK returns no closed window');
          const stale=await native('screenset_updateLastFocus',shown).then(()=>null,error=>error.code);
          same(stale,'INVALID_HANDLE','closed window capability cannot be reused');
          return {nativeVisible:true,closed:true,stale};
        } finally { await native(prefix+'Delete',owner,index); }
      });
  }

  await probe('windows-audit-sdk-metronome-pattern',['TimeMap_GetMetronomePattern'],
    'Compares default and extended click outputs, then verifies a real 7/8 pattern write and readback.',async sdk=>{
      check(await native('SetTempoTimeSigMarker',0,-1,0,-1,-1,120,7,8,false),'fixture meter marker');
      const read=async mode=>{
        const request=mode||'-';
        const [denominator,size,digest]=(await reference('probe-audit-sdk-values metronome 0 64 '+request)).split(' ').map(Number);
        const result=await sdk('TimeMap_GetMetronomePattern',0,0,mode,64);
        const pattern=result.out.pattern;
        same([result.returnValue,bytesFor(pattern).length,hashBytes(bytesFor(pattern))],
          [denominator,size,digest],'C++ metronome pattern');
        same(denominator,8,'7/8 denominator');
        return pattern;
      };
      const before=await read('EXTENDED');
      const ordinary=await read('');
      try {
        const written=before==='ABCABCD'?'AAABCDB':'ABCABCD';
        await sdk('TimeMap_GetMetronomePattern',0,0,'SET:'+written,64);
        const extended=await read('EXTENDED');
        same(extended,written,'new host click pattern');
        const compact=await read('');
        check(/^[12]{7}$/.test(compact),'seven legacy beat digits');
        return {before,ordinary,written,extended,compact};
      } finally { if(/^[A-D]{7}$/.test(before)) await native('TimeMap_GetMetronomePattern',0,0,'SET:'+before,64); }
    });

  await probe('windows-audit-sdk-metronome-skips',['TimeMap_GetMetronomePattern'],
    'Compares skipped beats against C++ in the actual 7/8 project click pattern.',async sdk=>{
      const api='TimeMap_GetMetronomePattern';
      const ref=mode=>reference('probe-audit-sdk-values metronome 0 64 '+mode).then(v=>v.split(' ').map(Number));
      check(await native('SetTempoTimeSigMarker',0,-1,0,-1,-1,120,7,8,false),'fixture meter marker');
      const base='ABCABCD', pattern='AB..ACD';
      const expect=value=>[8,bytesFor(value).length,hashBytes(bytesFor(value))];
      try {
        same((await ref('SET:'+pattern))[0],8,'C++ accepted the selected time signature');
        same(await ref('EXTENDED'),expect(pattern),'C++ persisted both skipped beats');
        await ref('SET:'+base);
        same(await ref('EXTENDED'),expect(base),'reset before bridge write');
        await sdk(api,0,0,'SET:'+pattern,64);
        same(await ref('EXTENDED'),expect(pattern),'bridge changes the actual host click pattern');
        const extended=await sdk(api,0,0,'EXTENDED',64);
        same([extended.returnValue,extended.out.pattern],[8,pattern],'bridge extended result');
        const legacy=await sdk(api,0,0,'',64);
        const bytes=bytesFor(legacy.out.pattern);
        same([legacy.returnValue,bytes.length,hashBytes(bytes)],await ref('-'),'legacy output matches C++');
        const rejected=await sdk(api,0,0,'SET:ABX.ACD',64).then(()=>null,error=>error.code);
        same(rejected,'INVALID_ARGUMENT','undocumented beat symbol rejected');
        same(await ref('EXTENDED'),expect(pattern),'rejected write leaves the host pattern intact');
        return {pattern,denominator:extended.returnValue,legacy:legacy.out.pattern,rejected};
      } finally { await ref('SET:'+base); }
    });

  await probe('windows-audit-sdk-metronome-triplet',['TimeMap_GetMetronomePattern'],
    'Compares triplet writes and their extended and legacy readback with C++.',async sdk=>{
      check(await native('SetTempoTimeSigMarker',0,-1,0,-1,-1,120,7,8,false),'fixture meter marker');
      const api='TimeMap_GetMetronomePattern';
      const ref=mode=>reference('probe-audit-sdk-values metronome 0 64 '+mode).then(v=>v.split(' ').map(Number));
      const base='ABCABCD';
      const observed=[];
      try {
        for (const pattern of ['A(BCD)BCAB','(ABC)(B.D)ABC']) {
          const bytes=bytesFor(pattern);
          await ref('SET:'+base);
          await ref('SET:'+pattern);
          const expected=await ref('EXTENDED'), legacy=await ref('-');
          same(expected,[8,bytes.length,hashBytes(bytes)],'C++ preserved the complete triplet pattern');
          await ref('SET:'+base);
          const result=await sdk(api,0,0,'SET:'+pattern,64);
          same(result.returnValue,8,'bridge preserved the denominator');
          same(await ref('EXTENDED'),expected,'bridge writes the same native pattern');
          same((await sdk(api,0,0,'EXTENDED',64)).out.pattern,pattern,'full triplet readback');
          const old=bytesFor((await sdk(api,0,0,'',64)).out.pattern);
          same([8,old.length,hashBytes(old)],legacy,'legacy pattern matches C++');
          observed.push(pattern);
        }
        same(await sdk(api,0,0,'SET:AB(CD)ABC',64).then(()=>null,error=>error.code),'INVALID_ARGUMENT','malformed triplet');
        return {written:observed,denominator:8};
      } finally { await ref('SET:'+base); }
    });

  for(const combine of [false,true]) {
    const api=combine?'LICE__SetTextCombineMode':'LICE__DrawText';
    await probe('windows-audit-evidence-font-'+(combine?'combine':'layout'),[api],
      'Compares actual SDK font pixels, bounded UTF-8 prefixes and measured rectangles.',async sdk=>{
        const expected=JSON.parse(await reference('probe-audit-font-matrix '+(combine?'combine':'draw')));
        const font=await native('LICE_CreateFont');
        const memory=await native('LICE_CreateBitmap',0,64,36);
        const scaled=await native('LICE_CreateBitmap',1,64,36);
        try {
          same(await native('method',scaled,'SetDrawingScale',384),384,'physical drawing scale');
          await native('LICE__SetFromHFont',font,{family:'Arial',height:14,weight:400},0);
          await native('LICE__SetTextColor',font,0x8040dd80);
          const cases=combine?[0,0x100,0x10000,0x20000,0x30100].flatMap(flag=>
            Array.from({length:6},(_,mode)=>[flag&0x20000?1:0,-1,0x40000020,flag|mode,.5]))
            .concat([[0,-1,32,0,0],[0,-1,32,0,1]]):
            [[0,0,0,0,1],[0,3,0,0,1],[0,-1,32,0,1],[0,-1,0x101,0,1],
              [0,-1,0x224,0,1],[0,-1,0x8020,0,1],[0,-1,0xc0000020,0,1],
              [1,-1,32,0,1],[-1,-1,0x410,0,1]];
          same(expected.length,cases.length,'complete native matrix');
          const rows=[];
          for(const [i,[storage,count,flags,mode,alpha]] of cases.entries()) {
            const bitmap=storage===0?memory:storage===1?scaled:null;
            if(bitmap) await native('LICE_Clear',bitmap,0xff102030);
            await (combine?sdk:native)('LICE__SetTextCombineMode',font,mode,alpha);
            const result=await (combine?native:sdk)('LICE__DrawText',font,bitmap,'Aé SDK & mix',count,[2,3,39,26],flags);
            const pixels=bitmap?await native('method',bitmap,'ReadPixels',0,0,storage===1?96:64,storage===1?54:36):[];
            const actual=[result.returnValue,result.out.rect,bitmapDigest(pixels),pixels.filter(c=>c!==0xff102030).length];
            same(actual,expected[i],'same native font result at row '+i);
            rows.push(actual);
          }
          check(rows.some(row=>row[3]>0),'real glyphs drawn to bitmap');
          if(!combine) check(rows.at(-1)[0]>0 && rows.at(-1)[3]===0,'native layout runs without a bitmap');
          if(combine) check(new Set(rows.map(row=>row[2])).size>5,'mix modes yield distinct pixels');
          return rows;
        } finally {
          await native('LICE__DestroyFont',font);
          await native('LICE__Destroy',scaled);
          await native('LICE__Destroy',memory);
        }
      });
  }

  await probe('windows-audit-evidence-explorer-outputs',['MediaExplorerGetLastPlayedFileInfo'],
    'Compares actual native Media Explorer output pointers with and without a preview.',async (sdk,mode)=>{
      const api='MediaExplorerGetLastPlayedFileInfo';
      const keys=['filenameOut','filemodeOut','selstartOut','selendOut','pitchshiftOut','voladjOut','rateadjOut','sourcebpmOut','extrainfoOut'];
      const ref=async(mask,cap)=>JSON.parse(await reference('probe-audit-explorer-outputs '+mask+' '+cap));
      const rows=[];
      const compare=async(mask,cap,before)=>{
        const values=keys.map((_,i)=>mask&(1<<i)?{omit:true}:null);
        const [filename,...rest]=values;
        const extra=rest.pop();
        const expected=await ref(mask,cap);
        const args=[filename,mask&1?0:cap,...rest,extra,mask&256?0:cap];
        const value=await sdk(api,...args);
        const actual=[+value.returnValue,...keys.filter((_,i)=>!(mask&(1<<i))).map(k=>value.out?.[k])];
        same(actual,expected,'individual C++ output values at mask '+mask);
        for(const [i,key] of keys.entries()) if(mask&(1<<i)) same(value.out?.[key]??null,null,'omitted '+key);
        if(!before) same(actual[0],1,'native preview availability');
        rows.push({mask,cap,expected});
      };
      await compare(0,64,true);
      const file='sdk-03103-preview-outputs-'+mode+'.wav';
      await reaper.fs.writeBinary(file,await reaper.fs.readBinary('source.wav'));
      check(await native('OpenMediaExplorer',directory+'/'+file,true),'opens native Media Explorer');
      await until(()=>ref(0,1024),values=>values[0]===1 && values[1].endsWith(file),'native preview');
      for(const mask of [1,2,4,8,16,32,64,128,256,0,511]) await compare(mask,mask===0?8:1024,false);
      return rows;
    });

  await probe('windows-audit-evidence-resampler-installed-modes',['Resampler_Create'],
    'Compares two consecutive native stereo blocks across the installed resampling modes.',async (sdk,mode)=>{
      const rows=[];
      for(let setting=0;setting<64;setting++) {
        if(!await native('Resample_EnumModes',setting)) break;
        const expected=JSON.parse(await reference('probe-audit-resampler-modes '+setting));
        const resampler=await sdk('Resampler_Create');
        check(resampler,'actual host resampler');
        const call=(...args)=>resourceMethod(mode,resampler,...args);
        try {
          await call('SetRates',48000,32000);
          const observed=[await call('Extended',0x1000,setting)];
          for(let block=0;block<2;block++) {
            const count=await call('ResamplePrepare',96,2);
            const input=Array.from({length:count*2},(_,i)=>((i+(i&1)*17+block*381)%127-63)/128);
            const output=await call('ResampleOut',input,96);
            const hash=output.reduce((h,value)=>Math.imul(h^(Math.sign(value)*Math.round(Math.abs(value)*1e8)),16777619)>>>0,2166136261);
            observed.push([count,output.length/2,hash]);
          }
          same(observed,expected,'same prepared frames and stereo samples');
          rows.push({setting,blocks:observed.slice(1)});
        } finally { await reaper.native.release(resampler); }
      }
      check(rows.length>1 && new Set(rows.map(r=>r.blocks[1][2])).size>1,'installed modes produce distinct stereo samples');
      return rows;
    });

  await probe('windows-audit-evidence-encoder-dialog-modes',['PCM_Sink_ShowConfig'],
    'Compares actual FLAC, MP3 and Ogg encoder dialog settings on a verified parent and the page window.',async sdk=>{
      const api='PCM_Sink_ShowConfig', parent=await native('GetMainHwnd');
      const rows=[];
      for(const tag of ['calf','l3pm','ggov']) {
        const expected=JSON.parse(await reference('probe-audit-encoder-dialog '+tag));
        if(!expected) continue;
        const bytes=Array.from(new TextEncoder().encode(tag));
        for(const owner of [parent,'self']) {
          const dialog=await sdk(api,bytes,4,owner);
          check(dialog,'configured host encoder accepts '+tag);
          try {
            const observed=await reaper.native.read(dialog);
            same(observed,expected,'same native format configuration for '+tag);
            rows.push({tag,parent:owner==='self'?'self':'host',bytes:observed.length});
          } finally { await reaper.native.release(dialog); }
          same(await reaper.native.read(dialog).then(()=>null,error=>error.code),'INVALID_HANDLE','configuration window released');
        }
      }
      check(rows.length>=4,'at least two alternate installed encoder dialogs');
      return rows;
    });

  await probe('windows-audit-evidence-encoder-extension-edges',['PCM_Sink_GetExtension'],
    'Compares missing and short encoder tags with the native extension lookup.',async sdk=>{
      const rows=[];
      for(const [kind,input,size] of [['empty',null,0],['short',[0,0,0],3],['zero',[0,0,0,0],4],
        ['unknown',[122,122,122,122],4],['evaw',[101,118,97,119],4],['calf',[99,97,108,102],4]]) {
        const expected=JSON.parse(await reference('probe-audit-encoder-extension-edge '+kind));
        const actual=await sdk('PCM_Sink_GetExtension',input,size).catch(error=>error.code);
        rows.push({kind,expected,actual});
      }
      check(rows[0].expected.length>0 && rows[1].expected===rows[0].expected && rows[2].expected==='' &&
        rows[3].expected==='' && rows[4].expected.toLowerCase().endsWith('wav') &&
        rows[5].expected.toLowerCase().endsWith('flac'),'native extension result '+JSON.stringify(rows));
      for(const row of rows) same(row.actual,row.expected,'extension parity for '+row.kind);
      return rows;
    });

  await probe('windows-audit-evidence-editor-multiple-takes',['MIDIEditor_EnumTakes'],
    'Compares actual active and secondary MIDI take GUIDs, both filters and the enumeration end.',async (sdk,mode)=>{
      const extra=await native('CreateNewMIDIItemInProj',target,8,10,false);
      const extraTake=await native('GetActiveTake',extra);
      check(await native('MIDI_InsertNote',extraTake,false,false,120,240,0,71,91,false),'secondary MIDI take');
      const src=await native('GetMediaItemTake_Source',extraTake);
      const main=await native('GetMediaItemTake_Source',take);
      const guid=async handle=>handle?(await native('GetSetMediaItemTakeInfo_String',handle,'GUID',null,false)).out.stringNeedBig:null;
      let editor;
      try {
        await native('SetMediaItemSelected',item,true);
        await native('Main_OnCommand',40153,0);
        editor=await until(()=>native('MIDIEditor_GetActive'),Boolean,'active MIDI editor');
        const attach=await resourceMethod(mode,src,'Extended',0x10008,main);
        check(attach.returnValue>0,'secondary source is attached');
        const rows=[];
        for(const editable of [false,true]) {
          const seen=[];
          for(const index of [0,1,2,99]) {
            const expected=await reference('probe-audit-editor-takes '+index+' '+Number(editable));
            const result=await sdk('MIDIEditor_EnumTakes',editor,index,editable);
            const actual=await guid(result);
            same(actual??'null',expected,'native take index '+index+' editable '+editable);
            seen.push(actual);
          }
          same(seen[0],await guid(take),'active take first');
          same(seen[3],null,'out-of-range index');
          rows.push(seen);
        }
        same(rows[0][1],await guid(extraTake),'actual secondary take appears');
        same(rows[0][2],null,'listing ends after the secondary take');
        return {all:rows[0],editable:rows[1]};
      } finally {
        if(editor) await native('MIDIEditor_OnCommand',editor,2);
        await native('DeleteTrackMediaItem',target,extra);
      }
    });

  await probe('windows-audit-evidence-take-spectrum-fields',['GetSetMediaItemTakeInfo'],
    'Checks spectral fade, gate, compressor, FFT, channel and frequency point fields against C++.',async sdk=>{
      const audio=await audioTake(target);
      const api='GetSetMediaItemTakeInfo', property=(key,value=null)=>sdk(api,audio.take,key,value);
      const read=async key=>Number(await reference('probe-audit-take-spectrum-field '+key));
      try {
        same(await property('IP_SPECEDIT:ADD'),0,'actual first spectral edit');
        const changed=[];
        for(const [key,input] of [['I_SPECEDIT:FFT_SIZE',2048],['F_SPECEDIT:0:FADE_IN',.125],['F_SPECEDIT:0:FADE_OUT',.25],
          ['F_SPECEDIT:0:FADE_LOW',.125],['F_SPECEDIT:0:FADE_HI',.375],['I_SPECEDIT:0:CHAN',0],
          ['I_SPECEDIT:0:FLAGS',1],['F_SPECEDIT:0:GATE_THRESH',.25],['F_SPECEDIT:0:GATE_FLOOR',.125],
          ['F_SPECEDIT:0:COMP_THRESH',.5],['F_SPECEDIT:0:COMP_RATIO',2]]) {
          await property(key,input);
          const actual=await property(key);
          same(actual,await read(key),'C++ value at '+key);
          same(actual,input,'property actually changed');
          changed.push([key,actual]);
        }
        const edges=[];
        for(const edge of ['TOP','BOT']) {
          const countKey='I_SPECEDIT:0:'+edge+'FREQ_CNT';
          const before=await property(countKey);
          await property('I_SPECEDIT:0:'+edge+'FREQ_ADD:0.25:1200',0);
          const count=await property(countKey);
          same(count,await read(countKey),'native point count');
          same(count,before+1,'added '+edge);
          let added=-1;
          for(let i=0;i<count;i++) {
            const pos='F_SPECEDIT:0:'+edge+'FREQ_POS:'+i, freq='F_SPECEDIT:0:'+edge+'FREQ_FREQ:'+i;
            const actual=await property(freq);
            same([await property(pos),actual],[await read(pos),await read(freq)],'point geometry');
            if(actual===1200) added=i;
          }
          check(added>=0,'frequency point inserted');
          await property('I_SPECEDIT:0:'+edge+'FREQ_DEL:'+added,0);
          same(await read(countKey),before,'native count after delete');
          edges.push({edge,before,added});
        }
        return {changed,edges};
      } finally { await native('DeleteTrackMediaItem',target,audio.item); }
    });

  await probe('windows-audit-evidence-send-envelope-channels',['GetSetTrackSendInfo'],
    'Compares routed channel bits, an actual send envelope and the end of send enumeration.',async sdk=>{
      const api='GetSetTrackSendInfo';
      const property=(name,value=null,index=0)=>sdk(api,track,0,index,name,value);
      const saved=(await native('GetTrackStateChunk',target,null,65536,false)).out.strNeedBig;
      const originals=[];
      try {
        const fields=[['I_SRCCHAN',-1],['I_SRCCHAN',1025],['I_SRCCHAN',2048],['I_DSTCHAN',1026],
          ['I_AUTOMODE',3],['I_SENDMODE',8],['I_MIDIFLAGS',2|(7<<5)|1024|(3<<14)|(2<<22)]];
        const rows=[];
        for(const [key,value] of fields) {
          originals.push([key,await native(api,track,0,0,key,null)]);
          await property(key,value);
          const actual=await property(key);
          const bytes=new TextEncoder().encode(String(actual));
          const expected=(await reference('probe-audit-sdk-values sendprop 0 128 '+key)).split(' ').map(Number);
          same([1,bytes.length,hashBytes(bytes)],expected,'C++ send setting at '+key);
          same(actual,value,'native routing stores value');
          rows.push([key,actual]);
        }
        const withEnvelope=saved.replace(/(^[ \t]*AUXRECV [^\r\n]+\r?\n)/m,
          '$1<AUXVOLENV\nACT 1 -1\nVIS 1 1 1\nARM 0\nDEFSHAPE 0 -1 -1\nPT 0 1 0\n>\n');
        if(withEnvelope===saved) blocked('Native fixture has no receiving track send state to attach an envelope.');
        check(await native('SetTrackStateChunk',target,withEnvelope,false),'native receiving track envelope');
        const key='P_ENV:<VOLENV';
        const expected=await reference('probe-audit-send-envelope '+key);
        const env=await property(key);
        if(expected==='null' || !env) blocked('Native receive chunk did not create a usable send envelope.');
        same((await native('GetSetEnvelopeInfo_String',env,'GUID',null,false)).out.stringNeedBig,expected,'same native envelope');
        same(await reference('probe-audit-send-envelope end'),'null','C++ send enumeration is exhausted');
        same(await property('I_DSTCHAN',null,99),null,'bridge send enumeration is exhausted');
        return {rows,envelope:expected};
      } finally {
        await native('SetTrackStateChunk',target,saved,false);
        for(const [key,value] of originals.reverse()) await native(api,track,0,0,key,value);
      }
    });

  await probe('windows-audit-evidence-item-fixed-lanes',['GetSetMediaItemInfo'],
    'Compares fixed lane assignment, playback modes and mute precedence on a private track.',async sdk=>{
      const api='GetSetMediaItemInfo';
      const get=(key)=>native('GetMediaTrackInfo_Value',target,key);
      const set=(key,value)=>native('SetMediaTrackInfo_Value',target,key,value);
      const previous=await get('I_FREEMODE');
      const sample=await audioTake(target);
      const property=(key,value=null)=>sdk(api,sample.item,key,value);
      const direct=async()=>JSON.parse(await reference('probe-audit-item-lane'));
      const read=async()=>[await property('I_FIXEDLANE'),await property('C_LANEPLAYS'),await property('C_MUTE_SOLO'),
        +await property('B_MUTE_ACTUAL'),+await property('B_MUTE'),+await property('B_FIXEDLANE_HIDDEN')];
      try {
        check(await set('I_FREEMODE',2),'turn on actual fixed lanes');
        await property('I_FIXEDLANE',1);
        const lane=await read();
        same(lane,await direct(),'SDK readback of actual lane');
        same(lane[0],1,'item moved to second lane');
        const rows=[];
        for(const play of [0,1,2]) {
          await native('SetMediaTrackInfo_Value',target,'C_LANEPLAYS:1',play);
          const actual=await read();
          same(actual,await direct(),'host read after setting lane playback '+play);
          check([0,1,2].includes(actual[1]),'native lane state is readable');
          rows.push(actual);
        }
        check(new Set(rows.map(r=>r[1])).size>=2,'lane playback actually changes');
        await property('C_MUTE_SOLO',-1);
        await property('B_MUTE_ACTUAL',true);
        const solo=await read();
        same(solo,await direct(),'actual mute preserves solo');
        same(solo.slice(2,5),[-1,1,0],'solo overrides actual mute');
        await property('B_MUTE',true);
        const muted=await read();
        same(muted,await direct(),'effective mute updates SDK state');
        same(muted.slice(2,5),[0,1,1],'ordinary mute clears override');
        return {lane,rows,solo,muted};
      } finally {
        await native('DeleteTrackMediaItem',target,sample.item);
        await set('I_FREEMODE',previous);
      }
    });

  await probe('windows-audit-evidence-marker-index-lane',['GetSetRegionOrMarkerInfo'],
    'Compares marker and region numbered, selected and shared read-only fields against C++.',async sdk=>{
      const api='GetSetRegionOrMarkerInfo', rows=[];
      for(const region of [false,true]) {
        const marker=await native('AddRegionOrMarker',0,region,.75,1.25,'SDK audit lane',313,0x10091af);
        check(marker,'native fixture marker');
        let number=313;
        try {
          await sdk(api,0,marker,'I_NUMBER',314);
          number=Number(await sdk(api,0,marker,'I_NUMBER',null));
          same(number,314,'new display number');
          await sdk(api,0,marker,'I_LANENUMBER',0);
          await sdk(api,0,marker,'B_UISEL',true);
          for(const key of ['I_INDEX','I_NUMBER','I_LANENUMBER','I_DISPLAYEDCOLOR','B_UISEL','B_VISIBLE','D_ENDPOS']) {
            const actual=await sdk(api,0,marker,key,null);
            const bytes=new TextEncoder().encode(String(Number(actual)));
            const direct=(await reference('probe-audit-sdk-values markerprop 0 128 '+key)).split(' ').map(Number);
            same([1,bytes.length,hashBytes(bytes)],direct,'native '+key);
            if(key==='B_UISEL') same(Number(actual),1,'actual UI selection');
            rows.push({region,key,value:actual});
          }
        } finally { await native('DeleteProjectMarker',0,number,region); }
      }
      return rows;
    });

  await probe('windows-audit-evidence-midi-aliases',
    ['GetMIDIInputName','GetMIDIInputNameNoAlias','GetMIDIOutputName','GetMIDIOutputNameNoAlias'],
    'Compares SDK aliases and raw device names after configuring actual MIDI devices.',async sdk=>{
      const observed={};
      const ref=step=>reference('probe-audit-midi-prefs '+step);
      for(const [side,suffix,counter,kind] of [['input','Input','GetNumMIDIInputs','midiin'],['output','Output','GetNumMIDIOutputs','midiout']]) {
        const named='GetMIDI'+suffix+'Name', raw=named+'NoAlias';
        const read=async(api,i,cap=256)=>native(api,i,null,cap);
        try {
          let device=-1, original='';
          const alias='SDK Audit '+suffix+' Alias';
          const total=await native(counter);
          for(let i=0;i<total;++i) {
            const result=await read(raw,i);
            if(result.returnValue && result.out.nameout && !result.out.nameout.includes('Virtual MIDI Keyboard')) {
              device=i;
              original=result.out.nameout;
              break;
            }
          }
          check(device>=0,'available physical or virtual MIDI '+side);
          if((await sdk(named,device,null,256)).out.nameout!==alias) {
            same(await ref('view-'+side),'open','open private preferences');
            try {
              same(await ref('navigate-'+side),'selected','actual device settings tree item');
              same(await ref('device '+original),'opening','actual MIDI device row');
              await until(()=>ref('alias-'+side),step=>step==='committed','device alias dialog');
              await ref('apply');
              await until(()=>read(named,device),result=>result.returnValue && result.out.nameout===alias,'device alias stored by host');
            } finally { await ref('close'); }
          }
          for(const [api,format,expected] of [[named,kind,alias],[raw,kind+'raw',original]]) {
            try {
              const rows=[];
              for(const capacity of [256,8]) {
                const result=await sdkText(sdk,api,[device],'nameout',format,device,capacity,true);
                check(result.status===1,'host device is available');
                same(result.text,expected.slice(0,capacity-1),'visible alias or raw name');
                rows.push({device,capacity,text:result.text});
              }
              check(original!==alias,'the configured alias differs from raw name');
              observed[api]={pass:true,observed:rows};
            } catch(error) { observed[api]={pass:false,error:error.message}; }
          }
        } catch(error) {
          observed[named]={pass:false,error:error.message};
          observed[raw]={pass:false,error:error.message};
        }
      }
      return observed;
    });

  await probe('windows-audit-evidence-peak-file-modes',['PeakGet_Create'],
    'Compares missing cache and decoder-specific cache reads with C++.',async (sdk,mode)=>{
      const rows=[];
      for(const [name,cached] of [['sdk-never-created.wav',false],['sdk-peak-lossy.mp3',true],
        ['sdk-peak-lossy.ogg',true]]) {
        if(cached && !(await reaper.fs.stat(name)).exists) continue;
        const path=directory+'/'+name;
        let rate=48000,channels=1;
        if(cached) {
          const source=await native('PCM_Source_CreateFromFile',path);
          check(source,'host decodes '+name);
          try {
            rate=await native('GetMediaSourceSampleRate',source);
            channels=await native('GetMediaSourceNumChannels',source);
            const begin=await native('PCM_Source_BuildPeaks',source,0);
            if(begin) {
              await until(()=>native('PCM_Source_BuildPeaks',source,1),r=>r===0,'native cache built');
              await native('PCM_Source_BuildPeaks',source,2);
            }
          } finally { await native('PCM_Source_Destroy',source); }
        }
        const expected=JSON.parse(await reference('probe-audit-peak-file '+name+' '+rate+' '+channels));
        const reader=await sdk('PeakGet_Create',path,rate,channels);
        try {
          if(!reader) same(expected,null,'C++ returns no cache');
          else {
            const resolution=await resourceMethod(mode,reader,'GetMaxPeakRes');
            const data=await resourceMethod(mode,reader,'GetPeakInfo',{channels,sampleRate:rate,rate:20,points:4,includeMin:true});
            same([resolution,data.points,...data.max],expected,'decoded native cached peaks');
            if(cached) check(data.points>0 && data.max.some(v=>v>0),'decoded cache has nonzero peaks');
          }
          rows.push({name,cached,result:expected});
        } finally { if(reader) await reaper.native.release(reader); }
      }
      if(rows.length!==3) blocked('Requires both MP3 and Ogg fixtures. Observed '+JSON.stringify(rows));
      return rows;
    });

  await probe('windows-audit-evidence-background-track-preview',['PlayTrackPreview2','StopTrackPreview2'],
    'Uses an explicit inactive project, real preview samples and a project-matched stop.',async sdk=>{
      const front=(await native('EnumProjects',-1,null,0)).returnValue;
      const background=(await native('EnumProjects',1,null,0)).returnValue;
      check(background && handle(background)!==handle(front),'real inactive tab');
      const ref=step=>reference('probe-audit-preview '+step);
      const source=await native('PCM_Source_CreateFromFile',directory+'/sdk-audit-sustained.wav');
      let preview;
      try {
        const playback=Number(await ref('background-play'));
        if(!(playback&1)) blocked('The host did not start transport in the inactive project.');
        const direct=Number(await ref('background'));
        if(!direct) blocked('The host did not start the direct SDK preview in the inactive tab.');
        const position=async()=>Number((await ref('read')).split(' ')[0]);
        await until(position,p=>p>.02,'native inactive preview advances');
        const stopped=Number(await ref('stop'));
        check(stopped>0,'direct stop in inactive tab');
        const result=await sdk('PlayTrackPreview2',background,{source,outputChannel:0,loop:true,volume:.125});
        same(result.returnValue,direct,'explicit target accepted by C++');
        preview=result.out.preview;
        const bridge=await until(()=>reaper.native.read(preview),p=>p.position>.02,'inactive bridge preview advances');
        same(await sdk('StopTrackPreview2',front,preview).then(()=>null,error=>error.code),'INVALID_ARGUMENT','wrong tab cannot stop it');
        same(await sdk('StopTrackPreview2',background,preview),stopped,'matching project stops preview');
        same(await reaper.native.read(preview).then(()=>null,error=>error.code),'INVALID_HANDLE','the registration has ended');
        preview=null;
        same(handle((await native('EnumProjects',-1,null,0)).returnValue),handle(front),'foreground tab unchanged');
        return {PlayTrackPreview2:{pass:true,observed:{position:bridge.position,target:'background'}},
          StopTrackPreview2:{pass:true,observed:{stop:stopped,stale:true}}};
      } finally {
        await ref('stop');
        if(preview) await reaper.native.release(preview);
        await ref('background-stop');
        if(source) await native('PCM_Source_Destroy',source);
      }
    });

  for(const [kind,api,stop] of [['hardware-mono','PlayPreview','StopPreview'],
    ['legacy-track','PlayTrackPreview','StopTrackPreview']]) {
    await probe('windows-audit-evidence-preview-'+kind,[api],
      'Compares looping playback with the native hardware or track-index route.',async sdk=>{
        const ref=step=>reference('probe-audit-preview '+step);
        const source=await native('PCM_Source_CreateFromFile',directory+'/sdk-audit-sustained.wav');
        let preview;
        try {
          const control=Number(await ref(kind));
          if(!control) blocked('The host does not start the requested native route.');
          await until(async()=>Number((await ref('read')).split(' ')[0]),v=>v>.05,'direct position advances');
          same(await ref('stop'),'1','direct preview stopped');
          const result=await sdk(api,{source,outputChannel:kind==='hardware-mono'?1024:1,loop:true,volume:.125});
          same(result.returnValue,control,'C++ route accepts descriptor');
          preview=result.out.preview;
          const value=await until(()=>reaper.native.read(preview),p=>p.position>.05,'bridge playback position');
          if(kind==='legacy-track') {
            const peak=await until(()=>native('Track_GetPeakInfo',target,0),value=>value>0.001,'audio reaches indexed track');
            check(peak>0.001,'track routing measured');
          }
          check(await native(stop,preview)>0,'host stops route');
          preview=null;
          return {kind,position:value.position,stopped:true};
        } finally {
          await ref('stop');
          if(preview) await reaper.native.release(preview);
          if(source) await native('PCM_Source_Destroy',source);
        }
      });
  }

  await probe('windows-audit-evidence-preview-alignment',['PlayPreviewEx'],
    'Compares explicit negative immediate start, measure alignment and buffer flags on the audio clock.',async sdk=>{
      const ref=step=>reference('probe-audit-preview '+step);
      const source=await native('PCM_Source_CreateFromFile',directory+'/sdk-audit-sustained.wav');
      let preview;
      const rows=[];
      const {item:extent}=await audioTake(target,false,'sdk-audit-sustained.wav',12);
      await native('SetMediaItemInfo_Value',extent,'B_MUTE',1);
      try {
        const startTransport=async()=>{
          await native('OnStopButton');
          await native('SetEditCurPos',4.4,false,false);
          await native('OnPlayButtonEx',0);
          await until(()=>native('GetPlayState'),state=>(state&1)!==0,'project audio transport running');
        };
        for(const [flags,align] of [[0,-4],[2,-2],[3,1]]) {
          await startTransport();
          const status=Number(await ref('aligned '+flags+' '+align));
          check(status>0,'SDK accepts flags and alignment');
          const cppInitial=Number((await ref('read')).split(' ')[0]);
          const cppFinal=await until(async()=>Number((await ref('read')).split(' ')[0]),x=>x>.02,'direct preview starts');
          await ref('stop');
          await startTransport();
          const result=await sdk('PlayPreviewEx',{source,outputChannel:0,loop:true,volume:.125},flags,align);
          same(result.returnValue,status,'native status with timing flags');
          preview=result.out.preview;
          const initial=(await reaper.native.read(preview)).position;
          const final=await until(()=>reaper.native.read(preview),p=>p.position>.02,'bridge preview starts');
          if(align>0) {
            check(cppInitial<.1 && initial<.1,'measure-aligned preview initially parked');
          }
          rows.push({flags,align,cppInitial,cppFinal,initial,final:final.position});
          await native('StopPreview',preview);
          preview=null;
        }
        return rows;
      } finally {
        await native('OnStopButton');
        await ref('stop');
        if(preview) await reaper.native.release(preview);
        await native('DeleteTrackMediaItem',target,extent);
        if(source) await native('PCM_Source_Destroy',source);
      }
    });

  for (const [variant,srcScale,dstScale,geometry] of [
    ['enlarged',0,512,[4,3,1,2,8,6,0xf1]],
    ['reduced',0,128,[9,11,1,2,4,5,0xf1]],
    ['bilinear',384,0,[6,6,2.01,2,4,4,0x1f1]],
    ['rounded',384,384,[4,4,2.01,2,4,4,0x1f1]],
    ['clipped-left',0,512,[4,3,-2,2,8,6,0xf1]],
    ['clipped-right',0,512,[4,3,9,2,8,6,0xf1]],
    ['clipped-top',0,512,[4,3,1,-3,8,6,0xf1]],
    ['clipped-bottom',0,512,[4,3,1,9,8,6,0xf1]],
  ]) await probe('windows-audit-mixed-scale-channels-'+variant,['LICE_ScaledBlit'],
    'Compares native integer channel copy with scaled geometry or near-integer source coordinates.',async sdk=>{
      const expected=(await reference('probe-audit-mixed-scale-channels '+variant)).trim().split(/\s+/).map(Number);
      check(expected.length===2 && expected[1]>0,'C++ changed channel bytes');
      const src=await native('LICE_CreateBitmap',1,12,12),dst=await native('LICE_CreateBitmap',1,16,16);
      try {
        if(srcScale) same(await native('method',src,'SetDrawingScale',srcScale),srcScale,'source scale');
        if(dstScale) same(await native('method',dst,'SetDrawingScale',dstScale),dstScale,'destination scale');
        if(variant.startsWith('clipped-')) {
          const pixels=Array.from({length:144},(_,i)=>(0xff42001c|((17+i)<<8))>>>0);
          await native('method',src,'WritePixels',0,0,12,12,pixels);
        } else await native('LICE_Clear',src,0xff42301c);
        await native('LICE_Clear',dst,0xff705038);
        const [dw,dh,sx,sy,sw,sh,flags]=geometry;
        await sdk('LICE_ScaledBlit',dst,src,3,5,dw,dh,sx,sy,sw,sh,.5,flags);
        const extent=dstScale?16*dstScale/256:16;
        const pixels=await native('method',dst,'ReadPixels',0,0,extent,extent);
        const changed=pixels.filter(pixel=>pixel!==0xff705038).length;
        same([bitmapDigest(pixels),changed],expected,'matching C++ channel and unchanged bytes');
        return {variant,changed,digest:expected[0]};
      } finally {
        await native('LICE__Destroy',dst);
        await native('LICE__Destroy',src);
      }
  });

  for(const [variant,srcScale,dstScale,geometry] of [
    ['reduced-left',128,0,[4,3,-4,0,8,6]],
    ['reduced-right',128,0,[4,3,4,0,8,6]],
    ['reduced-top',128,0,[4,3,0,-3,8,6]],
    ['reduced-bottom',128,0,[4,3,0,4,8,6]],
    ['mixed-right',128,384,[2,2,4,0,6,6]],
    ['enlarged-left',384,0,[6,6,-2,0,4,4]],
  ]) await probe('windows-audit-scaled-source-clip-'+variant,['LICE_ScaledBlit'],
    'Compares channel copy pixels when the scaled source rectangle is clipped.',async sdk=>{
      const expected=(await reference('probe-audit-scaled-source-clip '+variant)).trim().split(/\s+/).map(Number);
      check(expected.length===2 && expected[1]>0,'C++ changed channel bytes');
      const src=await native('LICE_CreateBitmap',1,12,12),dst=await native('LICE_CreateBitmap',1,16,16);
      try {
        same(await native('method',src,'SetDrawingScale',srcScale),srcScale,'source scale');
        if(dstScale) same(await native('method',dst,'SetDrawingScale',dstScale),dstScale,'destination scale');
        const sourceExtent=12*srcScale/256,destExtent=dstScale?16*dstScale/256:16;
        const pattern=Array.from({length:sourceExtent**2},(_,i)=>(0xff42001c|((17+i%211)<<8))>>>0);
        await native('method',src,'WritePixels',0,0,sourceExtent,sourceExtent,pattern);
        await native('LICE_Clear',dst,0xff705038);
        await sdk('LICE_ScaledBlit',dst,src,3,5,...geometry,.5,0xf1);
        const pixels=await native('method',dst,'ReadPixels',0,0,destExtent,destExtent);
        const changed=pixels.filter(pixel=>pixel!==0xff705038).length;
        same([bitmapDigest(pixels),changed],expected,'matching C++ channel and unchanged bytes');
        return {variant,changed,digest:expected[0]};
      } finally {
        await native('LICE__Destroy',dst);
        await native('LICE__Destroy',src);
      }
    });

  await probe('windows-audit-scaled-source-clip-storage-guard',['LICE_ScaledBlit'],
    'Rejects an enlarged source rectangle whose projected right edge exceeds physical storage.',async (sdk,mode,record)=>{
      const src=await native('LICE_CreateBitmap',1,12,12),dst=await native('LICE_CreateBitmap',1,16,16);
      try {
        same(await native('method',src,'SetDrawingScale',384),384,'source scale');
        await native('LICE_Clear',dst,0xff705038);
        const args=[dst,src,3,5,6,6,11,0,4,4,.5,0xf1];
        const error=await sdk('LICE_ScaledBlit',...args).then(()=>null,error=>error);
        check(error?.code==='INVALID_ARGUMENT' && error.message.includes('integer blit path'),'source footprint rejected');
        record('LICE_ScaledBlit',args,error.code);
        const pixels=await native('method',dst,'ReadPixels',0,0,16,16);
        check(pixels.every(pixel=>pixel===0xff705038),'rejected copy did not draw');
        return {changed:0};
      } finally {
        await native('LICE__Destroy',dst);
        await native('LICE__Destroy',src);
      }
    });

  await probe('windows-audit-mixed-scale-channels-limit',['LICE_ScaledBlit'],
    'Rejects mixed-scale channel copies when the host integer branch cannot be used.',async (sdk,mode,record)=>{
      const src=await native('LICE_CreateBitmap',1,12,12),dst=await native('LICE_CreateBitmap',1,16,16);
      try {
        same(await native('method',src,'SetDrawingScale',384),384,'source scale');
        await native('LICE_Clear',src,0xff42301c);
        await native('LICE_Clear',dst,0xff705038);
        for(const [dw,sx,flags] of [[5,2,0xf1],[6,2.08,0x1f1]]) {
          const args=[dst,src,3,5,dw,6,sx,2,4,4,.5,flags];
          const error=await sdk('LICE_ScaledBlit',...args).then(()=>null,error=>error);
          check(error?.code==='INVALID_ARGUMENT' && error.message.includes('integer blit path'),'unsupported branch rejected');
          record('LICE_ScaledBlit',args,error.code);
        }
        const pixels=await native('method',dst,'ReadPixels',0,0,16,16);
        check(pixels.every(pixel=>pixel===0xff705038),'rejected copies did not draw');
        return {guarded:2,changed:0};
      } finally {
        await native('LICE__Destroy',dst);
        await native('LICE__Destroy',src);
      }
    });

  await probe('windows-audit-mixed-scale-channels-clip-guard',['LICE_ScaledBlit'],
    'Preserves destination pixels when source clipping would overflow the scaled integer origin.',async (sdk,mode,record)=>{
      const src=await native('LICE_CreateBitmap',1,12,12),dst=await native('LICE_CreateBitmap',1,16,16);
      try {
        same(await native('method',dst,'SetDrawingScale',512),512,'destination scale');
        await native('LICE_Clear',dst,0xff705038);
        const args=[dst,src,-1,5,4194303,3,-8388605,2,8388606,6,.5,0xf1];
        const error=await sdk('LICE_ScaledBlit',...args).then(()=>null,error=>error);
        check(error?.code==='INVALID_ARGUMENT' && error.message.includes('integer blit path'),'scaled origin overflow rejected');
        record('LICE_ScaledBlit',args,error.code);
        const pixels=await native('method',dst,'ReadPixels',0,0,32,32);
        check(pixels.every(pixel=>pixel===0xff705038),'rejected copy did not draw');
        return {changed:0};
      } finally {
        await native('LICE__Destroy',dst);
        await native('LICE__Destroy',src);
      }
    });

  await probe('windows-audit-evidence-preview-align-large',['PlayPreviewEx'],
    'Compares a positive alignment beyond the former bridge limit on a rolling project.',async sdk=>{
      const ref=step=>reference('probe-audit-preview '+step);
      const source=await native('PCM_Source_CreateFromFile',directory+'/sdk-audit-sustained.wav');
      const {item}=await audioTake(target,false,'sdk-audit-sustained.wav',12);
      await native('SetMediaItemInfo_Value',item,'B_MUTE',1);
      const play=async()=>{
        await native('OnStopButton');
        await native('SetEditCurPos',4.4,false,false);
        await native('OnPlayButtonEx',0);
        await until(()=>native('GetPlayState'),state=>(state&1)!==0,'project audio transport running');
      };
      let preview;
      try {
        await play();
        const expected=Number(await ref('aligned 3 65'));
        const direct=Number((await ref('read')).split(' ')[0]);
        check(expected>0 && direct===0,'native registration is accepted and initially aligned');
        await ref('stop');
        await play();
        const result=await sdk('PlayPreviewEx',{source,outputChannel:0,loop:true,volume:.125},3,65);
        same(result.returnValue,expected,'large alignment status');
        preview=result.out.preview;
        const position=(await reaper.native.read(preview)).position;
        same(position,direct,'large alignment queues playback');
        return {alignment:65,position,registered:true};
      } finally {
        await ref('stop');
        if(preview) await reaper.native.release(preview);
        await native('OnStopButton');
        await native('DeleteTrackMediaItem',target,item);
        if(source) await native('PCM_Source_Destroy',source);
      }
    });

  await probe('windows-audit-evidence-stuff-dedicated-output',['StuffMIDIMessage'],
    'Captures native and bridge short messages at the same private virtual MIDI destination.',async sdk=>{
      if(!midiLoopback) blocked('The private Windows MIDI loopback was not started.');
      let output=-1;
      for(let i=0,total=await native('GetNumMIDIOutputs');i<total;i++) {
        const port=await native('GetMIDIOutputNameNoAlias',i,null,256);
        if(port.returnValue && port.out.nameout==='ReaWeb SDK Loopback') {output=i;break;}
      }
      if(output<0) blocked('The named virtual MIDI port is not available.');
      const read=async()=>((await reaper.fs.readText('sdk-midi-loopback.txt').catch(()=>''))).trim().split(/\r?\n/).filter(Boolean);
      const initial=(await read()).length;
      same(await reference('probe-audit-stuff-output '+output),'sent','send short native messages');
      const expected=await until(read,rows=>rows.length>=initial+2,'native destination sees the note pair');
      await sdk('StuffMIDIMessage',16+output,0x9e,71,91);
      await sdk('StuffMIDIMessage',16+output,0x8e,71,0);
      const observed=await until(read,rows=>rows.length>=expected.length+2,'bridge destination sees note pair');
      same(observed.slice(expected.length),expected.slice(initial),'exact observed destination bytes');
      same(observed.slice(expected.length),['158 71 91','142 71 0'],'channel, note and release');
      return {output,route:'dedicated loopback',wire:observed.slice(expected.length)};
    });

  await probe('windows-audit-evidence-prompt-midi-section',['PromptForAction'],
    'Selects a real command from the MIDI editor section and verifies the returned action ID.',async sdk=>{
      const control=step=>reference('probe-audit-prompt-section '+step);
      const pick=async()=>{
        const step=await control('pick');
        if(step!=='selected') blocked('The host did not expose an enabled selection button. '+step);
      };
      let nativeOpen=false, bridgeOpen=false;
      try {
        await control('open');
        nativeOpen=true;
        await pick();
        const expected=await until(async()=>Number(await control('poll')),n=>n>0,'native selection returned');
        same(expected,40954,'selected MIDI notation action');
        await control('close');
        nativeOpen=false;
        await sdk('PromptForAction',1,40954,32060);
        bridgeOpen=true;
        await pick();
        same(await until(()=>sdk('PromptForAction',0,0,32060),n=>n>0,'bridge returned selected command'),expected,'MIDI section command');
        await sdk('PromptForAction',-1,0,32060);
        bridgeOpen=false;
        return {section:32060,id:expected};
      } finally {
        if(bridgeOpen) await native('PromptForAction',-1,0,32060);
        if(nativeOpen) await control('close');
      }
    });

  await probe('windows-audit-evidence-track-fields',['GetSetMediaTrackInfo'],
    'Compares text properties, real envelope identity, lane settings and the remaining integer bitfields.',async sdk=>{
      const api='GetSetMediaTrackInfo', property=(key,value=null)=>sdk(api,track,key,value);
      const ref=async key=>JSON.parse(await reference('probe-audit-track-field '+key));
      const saved=(await native('GetTrackStateChunk',track,null,65536,false)).out.strNeedBig;
      const rows=[];
      const read=async key=>{
        const value=await property(key);
        const expected=await ref(key);
        const observed=typeof value==='boolean'?+value:value;
        same(observed,expected,'C++ field '+key);
        return observed;
      };
      try {
        const fields=[['P_NAME','SDK audit track'],['P_ICON','sdk-audit-icon.png'],
          ['P_EXT:REAWEBAUDIT039','managed SDK state'],['P_RAZOREDITS','0.125 0.625 ""'],
          ['P_RAZOREDITS_EXT','0.125 0.625 "" 0 1'],['I_RECMODE',4],['I_RECMODE_FLAGS',2],['I_RECMON',2],
          ['I_RECINPUT',4096|(62<<5)|3],['I_MIDI_INPUT_CHANMAP',13],['I_MIDI_CTL_CHAN',4],
          ['I_MIDI_TRACKSEL_FLAG',3],['I_VUMODE',12|32],['I_PERFFLAGS',3],['I_PANMODE',6],
          ['D_DUALPANL',-.25],['D_DUALPANR',.5],['I_PANLAW_FLAGS',2],['C_MAINSEND_OFFS',2],
          ['C_MAINSEND_NCH',1],['F_MCP_FXPARM_SCALE',.375],['F_MCP_SENDRGN_SCALE',.625],
          ['F_TCP_FXPARM_SCALE',.5],['I_PLAY_OFFSET_FLAG',2],['D_PLAY_OFFSET',128]];
        for(const [key,value] of fields) {
          await property(key,value);
          const actual=await read(key);
          if(!key.startsWith('P_RAZOR') && key!=='P_ICON') same(actual,value,'actual update at '+key);
          rows.push([key,actual]);
        }
        await property('I_FREEMODE',2);
        await native('UpdateTimeline');
        await property('C_LANESETTINGS',16);
        same(await read('C_LANESETTINGS'),16,'actual lane behavior bits');
        await property('P_LANENAME:0','SDK lane');
        same(await read('P_LANENAME:0'),'SDK lane','actual fixed lane name');
        const geometry=await read('P_UI_RECT:tcp.size');
        check(typeof geometry==='string' && geometry.length>3,'actual track UI geometry');
        const envelope=await native('GetFXEnvelope',track,0,0,true);
        check(envelope,'actual fixture envelope');
        const guid=(await native('GetSetEnvelopeInfo_String',envelope,'GUID',null,false)).out.stringNeedBig;
        const key='P_ENV:'+guid;
        same(await ref(key),guid,'direct SDK envelope GUID');
        same(await property(key),envelope,'same borrowed envelope handle');
        same(await property('P_ENV:<SDK039_MISSING'),null,'missing envelope');
        return {rows,geometry,lane:true,envelope:guid};
      } finally { await native('SetTrackStateChunk',track,saved,false).catch(()=>false); }
    });

  await probe('windows-audit-evidence-project-record-format',['GetSetProjectInfo_String'],
    'Changes the actual recording path and encoder format and compares SDK readback.',async sdk=>{
      const api='GetSetProjectInfo_String';
      const read=async key=>(await native(api,0,key,'',false)).out.valuestrNeedBig;
      const direct=(key,value)=>reference('probe-audit-project-write '+key+' '+(value||'-'));
      const rows=[];
      for(const [key,value] of [['RECORD_PATH','sdk-039-record'],['RECORD_FORMAT','calf']]) {
        const previous=await read(key);
        try {
          check((await direct(key,value)).startsWith('1 '),'native write succeeds for '+key);
          const expected=await read(key);
          check(expected && expected!==previous,'actual host setting changes for '+key);
          await direct(key,previous);
          const result=await sdk(api,0,key,value,true);
          check(result===true,'bridge write succeeds for '+key);
          const actual=await read(key);
          same(actual,expected,'host state matches for '+key);
          rows.push({key,actual});
        } finally {
          await native(api,0,key,previous,true);
        }
      }
      return rows;
    });

  await probe('windows-audit-evidence-project-string-fields',['GetSetProjectInfo_String'],
    'Compares ruler-lane and marker mappings and project format, path and metadata settings.',async sdk=>{
      const api='GetSetProjectInfo_String';
      const access=async(key,value,write)=>{
        try { return await sdk(api,0,key,value,write); }
        catch(error) { throw Error(`${write?'write':'read'} ${key}: ${error.code??''} ${error.message}`); }
      };
      const write=(key,value)=>access(key,value,true);
      const state=[];
      const read=async(key,input='')=>{
        const direct=await reference('probe-audit-project-string '+key+' '+(input||'-'));
        const result=await access(key,input,false);
        const value=result.out.valuestrNeedBig??'';
        const bytes=new TextEncoder().encode(value);
        if(key==='RENDER_TARGETS') same([+result.returnValue,value],JSON.parse(direct).slice(0,2),'C++ project string '+key);
        else same([+result.returnValue,bytes.length,hashBytes(bytes)],direct.split(' ').map(Number),'C++ project string '+key);
        return {status:+result.returnValue,value};
      };
      const marker=await native('AddRegionOrMarker',0,false,2,2,'SDK map marker',739,0);
      try {
        check(marker,'actual project marker handle');
        const actions=JSON.parse(await reference('probe-audit-ruler-actions list'));
        const action=actions.find(([,text])=>/quick.add|without prompt/i.test(text));
        if(!action) blocked('No unprompted ruler lane action: '+JSON.stringify(actions));
        const lanes=await native('GetSetProjectInfo',0,'RULER_LANE_COUNT',0,false);
        await native('Main_OnCommand',action[0],0);
        same(await native('GetSetProjectInfo',0,'RULER_LANE_COUNT',0,false),lanes+1,'actual ruler lane inserted');
        const found=[];
        for(let i=0;i<lanes+1;i++) {
          const value=await read('RULER_LANE_GUID:'+i);
          if(value.status && /^\{[\da-f-]+\}$/i.test(value.value)) found.push([i,value.value]);
        }
        if(!found.length) blocked('No ruler lane GUID was created by the isolated project.');
        const [lane,laneGuid]=found.at(-1);
        const guid=(await native('GetSetRegionOrMarkerInfo_String',0,marker,'GUID',null,false)).out.stringNeedBig;
        const index=await native('GetSetRegionOrMarkerInfo',0,marker,'I_INDEX',null);
        same((await read('MARKER_GUID:'+index)).value,guid,'positive legacy index-GUID mapping');
        const reverse=await read('MARKER_INDEX_FROM_GUID:'+guid);
        same(Number(reverse.value),index,'positive GUID-index mapping');
        for(const [key,value] of [['RULER_LANE_NAME:'+lane,'SDK ruler lane'],['OPENCOPY_CFGIDX','2'],['RECTAG','sdk-039'],
          ['RECORD_PATH','sdk-primary'],['RECORD_PATH_SECONDARY','sdk-secondary'],['RECORD_FORMAT','calf'],
          ['APPLYFX_FORMAT','l3pm'],['RENDER_FORMAT2','evaw']]) {
          const before=await read(key);
          let expected=null;
          if(['RECORD_FORMAT','APPLYFX_FORMAT','RENDER_FORMAT2'].includes(key)) {
            const direct=await reference('probe-audit-project-write '+key+' '+value);
            check(direct.startsWith('1 '),'native SDK writes '+key+' '+direct);
            expected=await read(key);
            check(expected.status && expected.value,'native SDK exposes actual '+key);
            await reference('probe-audit-project-write '+key+' '+(before.value||'-'));
          }
          const supported=await write(key,value);
          const actual=await read(key);
          state.push({key,previous:before.value,supported,current:actual.value});
          if(expected) same(actual,expected,'actual native format at '+key);
          else if(supported) check(actual.value!==before.value || actual.value===value,'actual value at '+key);
        }
        const meta='ID3:TALB';
        const previous=(await read('RENDER_METADATA',meta)).value;
        state.push({key:'RENDER_METADATA',previous,supported:true});
        await write('RENDER_METADATA',meta+'|SDK audit album');
        same((await read('RENDER_METADATA',meta)).value,'SDK audit album','actual render metadata value');
        check((await read('RENDER_METADATA')).value.includes(meta),'metadata identifier enumeration');
        const targets=await read('RENDER_TARGETS');
        same((await read('RULER_LANE_NAME:'+lane)).value,'SDK ruler lane','actual lane name');
        return {legacyMarker:true,rulerGuid:laneGuid,targets:targets.value,
          settings:state.map(({key,current,supported})=>({key,current,supported}))};
      } finally {
        for(const {key,previous,supported} of state.reverse()) {
          if(supported) await native(api,0,key,key==='RENDER_METADATA'?'ID3:TALB|'+previous:previous,true).catch(()=>false);
        }
        await native('DeleteProjectMarker',0,739,false).catch(()=>false);
      }
    });

  await probe('windows-audit-evidence-render-statistics',['GetSetProjectInfo_String'],
    'Collects real PEAK and LUFS results from a dry render and compares both SDK result formats.',async sdk=>{
      const api='GetSetProjectInfo_String';
      const source=await native('PCM_Source_CreateFromFile',directory+'/source.wav');
      try {
        same(await native('CalcMediaSrcLoudness',source),1,'isolated WAV successfully dry-rendered');
        const rows=[];
        const previous={};
        try {
          for(const [key,value] of [['RENDER_FILE',directory],['RENDER_PATTERN','sdk-040-render-target'],['RENDER_FORMAT','evaw']]) {
            previous[key]=(await native(api,0,key,'',false)).out.valuestrNeedBig;
            check(await native(api,0,key,value,true),'isolated render target sets '+key);
          }
          const expected=JSON.parse(await reference('probe-audit-project-string RENDER_TARGETS -'));
          const result=await sdk(api,0,'RENDER_TARGETS','',false);
          const text=result.out.valuestrNeedBig;
          check(text?.includes('sdk-040-render-target'),'actual named render target');
          const bytes=new TextEncoder().encode(text);
          same([+result.returnValue,text],expected.slice(0,2),'actual C++ render target');
          rows.push({key:'RENDER_TARGETS',bytes:bytes.length,text});
        } finally {
          for(const [key,value] of Object.entries(previous)) await native(api,0,key,value,true);
        }
        for(const key of ['RENDER_STATS','RENDER_STATS_SUMMARY']) {
          const expected=(await reference('probe-audit-project-string '+key+' -')).split(' ').map(Number);
          const result=await sdk(api,0,key,'',false);
          const text=result.out.valuestrNeedBig;
          check(/LUFS|PEAK/i.test(text||''),'actual render metric in '+key);
          const bytes=new TextEncoder().encode(text);
          same([+result.returnValue,bytes.length,hashBytes(bytes)],expected,'actual C++ '+key);
          rows.push({key,bytes:bytes.length,text});
        }
        return rows;
      } finally { await native('PCM_Source_Destroy',source); }
    });

  await probe('windows-audit-evidence-render-action',['GetSetProjectInfo_String'],
    'Runs the official selected-items dry-render action through the project string API.',async (sdk,mode)=>{
      const test='windows-audit-evidence-render-action';
      const media=await audioTake(target,false,'source.wav',.5);
      await native('SetMediaItemSelected',item,false);
      await native('SetMediaItemSelected',media.item,true);
      try {
        const rows=[];
        for(const key of ['RENDER_STATS','RENDER_STATS_SUMMARY']) {
          const stage=part=>reaper.fs.writeText('sdk-current.txt',test+' '+mode+' '+key+' '+part,{overwrite:true});
          await stage('direct');
          const expected=(await reference('probe-audit-project-string '+key+' 42437')).split(' ').map(Number);
          if(!expected[0] || !expected[1]) blocked('C++ dry-run action returned no '+key);
          await stage('bridge');
          const value=await sdk('GetSetProjectInfo_String',0,key,'42437',false);
          const text=value.out.valuestrNeedBig;
          check(/LUFS|PEAK/i.test(text||''),'actual action returned render metrics');
          const bytes=new TextEncoder().encode(text);
          same([+value.returnValue,bytes.length,hashBytes(bytes)],expected,'C++ action output for '+key);
          rows.push({key,bytes:bytes.length});
        }
        return rows;
      } finally { await native('DeleteTrackMediaItem',target,media.item); }
    });

  await probe('windows-audit-evidence-preview-fade-in',['StartPreviewFade'],
    'Measures the actual fade-in envelope independently of the already verified fade-out.',async sdk=>{
      const ref=operation=>reference('probe-audit-preview '+operation);
      const source=await native('PCM_Source_CreateFromFile',directory+'/sdk-audit-sustained.wav');
      const meter=async()=>[Number((await ref('meter-read')).split(' ')[0]),await native('Track_GetPeakInfo',target,0)];
      const sample=async fade=>{
        const baseline=await until(meter,v=>v[1]>.001,'native preview is audible');
        const status=await fade();
        check(status>0,'fade-in accepted');
        const start=await meter();
        const early=await until(meter,v=>v[0]>start[0]+4096,'fade-in starts rendering');
        const later=await until(meter,v=>v[0]>start[0]+65000 && v[1]>.001,'fade-in reaches normal output',160);
        if(!(early[1]<later[1]*.7)) blocked('No audible fade-in ramp at captured frames '+JSON.stringify({baseline,early,later}));
        return {early:early[1],late:later[1],status,firstFrame:start[0]};
      };
      let preview;
      const {item:extent}=await audioTake(target,false,'sdk-audit-sustained.wav',12);
      await native('SetMediaItemInfo_Value',extent,'B_MUTE',1);
      try {
        await native('SetEditCurPos',1.1,false,false);
        await native('OnPlayButtonEx',0);
        await until(()=>native('GetPlayState'),state=>(state&1)!==0,'project audio transport running');
        same(await ref('meter-start'),'registered','hardware buffer observer');
        check(Number(await ref('track-ex-nonloop'))>0,'native non-looping preview starts');
        const expected=await sample(async()=>Number(await ref('fade-in')));
        same(await ref('stop'),'1','native preview stopped');
        const result=await native('PlayTrackPreview2Ex',0,{source,track:target,loop:false,volume:.01},1,-1);
        check(result.returnValue>0,'bridge starts equivalent preview');
        preview=result.out.preview;
        const observed=await sample(()=>sdk('StartPreviewFade',0,preview,1.25,1));
        same(observed.status,expected.status,'native and bridge fade status');
        return {native:expected,bridge:observed};
      } finally {
        await ref('stop');
        await ref('meter-stop');
        await native('OnStopButton');
        await native('DeleteTrackMediaItem',target,extent);
        if(preview) await reaper.native.release(preview);
        if(source) await native('PCM_Source_Destroy',source);
      }
    });

  await probe('windows-audit-evidence-preview-fade-long',['StartPreviewFade'],
    'Confirms a 61-second fade begins rendering in C++ and the bridge.',async sdk=>{
      const ref=step=>reference('probe-audit-preview '+step);
      const source=await native('PCM_Source_CreateFromFile',directory+'/sdk-audit-sustained.wav');
      const {item}=await audioTake(target,false,'sdk-audit-sustained.wav',12);
      await native('SetMediaItemInfo_Value',item,'B_MUTE',1);
      const peak=()=>native('Track_GetPeakInfo',target,0);
      const frames=async()=>Number((await ref('meter-read')).split(' ')[0]);
      const sample=async (participant,fade)=>{
        const before=await until(peak,value=>value>.001,participant+' unfaded track is audible');
        const result=await fade();
        check(result>0,'61-second fade accepted');
        const start=await frames();
        await until(frames,value=>value>=start+8192,'fade advances the audio clock');
        const after=await peak();
        check(after>=0 && after<before*.2,'long fade attenuates the actual track '+JSON.stringify({before,after}));
        return {result,before,after};
      };
      let preview;
      try {
        await native('SetEditCurPos',1.1,false,false);
        await native('OnPlayButtonEx',0);
        await until(()=>native('GetPlayState'),state=>(state&1)!==0,'project audio transport running');
        same(await ref('meter-start'),'registered','audio clock observer');
        check(Number(await ref('track-ex-nonloop'))>0,'direct long preview starts');
        const direct=await sample('C++',async()=>Number(await ref('fade-in-long')));
        same(await ref('stop'),'1','direct preview stopped');
        const result=await native('PlayTrackPreview2Ex',0,{source,track:target,loop:false,volume:.01},1,-1);
        check(result.returnValue>0,'bridge long preview starts');
        preview=result.out.preview;
        const bridge=await sample('Bridge',()=>sdk('StartPreviewFade',0,preview,61,1));
        same(bridge.result,direct.result,'long fade return value');
        return {seconds:61,direct,bridge};
      } finally {
        await ref('stop');
        await ref('meter-stop');
        if(preview) await reaper.native.release(preview);
        await native('OnStopButton');
        await native('DeleteTrackMediaItem',target,item);
        if(source) await native('PCM_Source_Destroy',source);
      }
    });

  await probe('windows-audit-evidence-midi-sink-configs',['PCM_Sink_CreateMIDIFile','PCM_Sink_CreateMIDIFileEx'],
    'Uses a native MIDI format tag and compares exact SMF headers, channel notes and timing.',async (sdk,mode)=>{
      const direct=await reference('probe-audit-midi-export-config '+mode);
      if(direct==='no-midi-tag') blocked('The SDK PCM sink enumeration does not publish a separate MIDI format tag.');
      const [config,standard,ex,background]=JSON.parse(direct);
      const rows={};
      for(const [api,expected] of [['PCM_Sink_CreateMIDIFile',standard],['PCM_Sink_CreateMIDIFileEx',ex]]) {
        check(expected[0]>0,'native MIDI factory accepts the installed tag');
        const name='sdk-039-'+api+'-'+mode+'.mid';
        const project=(await native('EnumProjects',-1,null,0)).returnValue;
        const args=[directory+'/'+name,config,config.length,111,672];
        const sink=await sdk(api,...(api.endsWith('Ex')?[project,...args]:args));
        check(sink,'bridge opens the same MIDI format');
        const list=await native('MIDI_eventlist_Create');
        try {
          await native('method',list,'AddItem',{frameOffset:4800,bytes:[0x92,71,106]});
          await native('method',list,'AddItem',{frameOffset:12000,bytes:[0x82,71,7]});
          await native('method',sink,'WriteMIDI',list,24000,48000);
        } finally {
          await reaper.native.release(sink);
          await reaper.native.release(list);
        }
        const actual=Array.from(await reaper.fs.readBinary(name));
        same(actual,Array.from(await reaper.fs.readBinary(expected[1])),'native SMF file bytes');
        same(String.fromCharCode(...actual.slice(0,4)),'MThd','standard MIDI header');
        same(actual[12]*256+actual[13],672,'exact PPQ');
        const includes=(type)=>actual.some((_,i)=>actual[i]===type && actual[i+1]===71);
        check(includes(0x92) && includes(0x82),'event stream contains both MIDI edges');
        rows[api]={pass:true,observed:{config,bytes:actual.length,ppq:672,nativeInactive:background[0]}};
      }
      return rows;
    });

  for(const api of ['PCM_Sink_CreateMIDIFile','PCM_Sink_CreateMIDIFileEx']) {
    const extended=api.endsWith('Ex');
    await probe('windows-audit-evidence-midi-config-'+(extended?'project':'standard'),[api],
      'Uses installed codec tags as configuration, then compares actual SMF headers and events.',async (sdk,mode)=>{
        const rows=[];
        for(const tag of ['evaw','calf']) {
          const direct=JSON.parse(await reference('probe-audit-midi-export-config '+mode+' '+tag));
          const [config]=direct;
          const expected=direct[extended?2:1];
          if(!expected[0]) blocked('Native MIDI factory does not accept '+tag);
          const name='sdk-040-midi-'+mode+'-'+tag+'.mid';
          const project=(await native('EnumProjects',-1,null,0)).returnValue;
          const args=[directory+'/'+name,config,config.length,111,672];
          const sink=await sdk(api,...(extended?[project,...args]:args));
          check(sink,'same MIDI format accepted');
          const list=await native('MIDI_eventlist_Create');
          try {
            await native('method',list,'AddItem',{frameOffset:4800,bytes:[0x92,71,106]});
            await native('method',list,'AddItem',{frameOffset:12000,bytes:[0x82,71,7]});
            await native('method',sink,'WriteMIDI',list,24000,48000);
          } finally {
            await reaper.native.release(sink);
            await reaper.native.release(list);
          }
          const actual=Array.from(await reaper.fs.readBinary(name));
          same(actual,Array.from(await reaper.fs.readBinary(expected[1])),'exact native SMF for '+tag);
          same(String.fromCharCode(...actual.slice(0,4)),'MThd','valid MIDI file');
          same(actual[12]*256+actual[13],672,'requested resolution');
          check([0x92,0x82].every(note=>actual.some((v,i)=>v===note && actual[i+1]===71)),'actual note edges');
          rows.push({tag,bytes:actual.length,division:672,inactiveCxx:direct[3][0]});
        }
        return rows;
      });
  }

  await probe('windows-audit-evidence-midi-config-inactive',['PCM_Sink_CreateMIDIFileEx'],
    'Compares an inactive-project MIDI sink with another tempo map and confirms the foreground is unchanged.',async (sdk,mode)=>{
      const project=(await native('EnumProjects',1,null,0)).returnValue;
      const foreground=(await native('EnumProjects',-1,null,0)).returnValue;
      check(project && handle(project)!==handle(foreground),'actual second project tab');
      await native('SetCurrentBPM',project,77,false);
      check(Math.abs(await native('TimeMap2_timeToQN',project,2)-await native('TimeMap2_timeToQN',foreground,2))>.1,
        'actual distinct tempo maps');
      const [config,,active,inactive]=JSON.parse(await reference('probe-audit-midi-export-config '+mode+' evaw'));
      check(active[0]>0 && inactive[0]>0,'native MIDI sinks available for both project tabs');
      const name='sdk-040-midi-inactive-'+mode+'.mid';
      const sink=await sdk('PCM_Sink_CreateMIDIFileEx',project,directory+'/'+name,config,4,111,672);
      check(sink,'bridge creates an inactive project sink');
      const list=await native('MIDI_eventlist_Create');
      try {
        await native('method',list,'AddItem',{frameOffset:4800,bytes:[0x92,71,106]});
        await native('method',list,'AddItem',{frameOffset:12000,bytes:[0x82,71,7]});
        await native('method',sink,'WriteMIDI',list,24000,48000);
      } finally {
        await reaper.native.release(sink);
        await reaper.native.release(list);
      }
      const actual=Array.from(await reaper.fs.readBinary(name));
      same(actual,Array.from(await reaper.fs.readBinary(inactive[1])),'inactive project SDK MIDI bytes');
      same(handle((await native('EnumProjects',-1,null,0)).returnValue),handle(foreground),'front tab stays selected');
      return {inactive:true,distinctTempo:true,bytes:actual.length};
    });

  await probe('windows-audit-evidence-existing-peak-cache',['PCM_Source_BuildPeaks'],
    'Reopens a native-written peak cache and verifies that no rebuild is requested and waveform extrema are available.',async (sdk,mode)=>{
      const name='sdk-040-cache-'+mode+'.wav';
      await reaper.fs.writeBinary(name,await reaper.fs.readBinary('source.wav'),{overwrite:true});
      const expected=(await reference('probe-audit-build-cached '+mode)).split(' ').map(Number);
      check(expected[0]>0,'fresh native decoder generates a cache');
      same(expected[1],0,'native decoder detects the existing cache on reopen');
      const source=await native('PCM_Source_CreateFromFile',directory+'/'+name);
      try {
        same(await sdk('PCM_Source_BuildPeaks',source,0),expected[1],'same cached result');
        const data=await resourceMethod(mode,source,'GetPeakInfo',{channels:1,rate:40,points:8,start:0});
        check(data.points>0 && data.max.some(x=>x>.08),'cached waveform is readable');
        return {reused:true,points:data.points};
      } finally { await native('PCM_Source_Destroy',source); }
    });

  await probe('windows-audit-evidence-borrowed-peak-cache',['PCM_Source_BuildPeaks'],
    'Checks cache reuse on an actual live take source and records any bridge ownership difference.',async (sdk,mode,record)=>{
      const name='sdk-040-cache-'+mode+'.wav';
      await reaper.fs.writeBinary(name,await reaper.fs.readBinary('source.wav'),{overwrite:true});
      const own=(await reference('probe-audit-build-cached '+mode)).split(' ').map(Number);
      same(own[1],0,'prior cache exists');
      const media=await audioTake(target,false,name,.5);
      try {
        const source=await native('GetMediaItemTake_Source',media.take);
        const raw=(await reference('probe-audit-build-borrowed cache')).split(' ').map(Number);
        check(raw[0]===0 && raw[1]>0,'C++ uses the live take cache');
        const result=await sdk('PCM_Source_BuildPeaks',source,0).then(value=>({value}),error=>({error:error.code}));
        if(result.error==='INVALID_ARGUMENT') record('PCM_Source_BuildPeaks',[source,0],result);
        else same(result.value,raw[0],'same native cached response on borrow');
        return {nativeStart:raw[0],nativePoints:raw[1],bridge:result};
      } finally { await native('DeleteTrackMediaItem',target,media.item); }
    });

  for (const suffix of ['wav','aiff','flac','mp3','ogg']) await probe(
    'windows-audit-evidence-borrowed-peak-'+(suffix==='wav'?'phases':suffix),['PCM_Source_BuildPeaks'],
    'Builds peaks through an independent decoder and compares native start, finish and waveform output.',async (sdk,mode)=>{
      const shown=await native('GetMediaTrackInfo_Value',target,'B_SHOWINTCP');
      const audio=await reaper.fs.readBinary(suffix==='wav'?'source.wav':'sdk-decoder.'+suffix);
      const make=async label=>{
        const filename='sdk-borrowed-peaks-'+mode+'-'+label+'.'+suffix;
        await reaper.fs.writeBinary(filename,audio,{overwrite:true});
        return audioTake(target,false,filename,.5);
      };
      let media;
      try {
        await native('SetMediaTrackInfo_Value',target,'B_SHOWINTCP',0);
        media=await make('native');
        const raw=(await reference('probe-audit-build-borrowed phases')).split(' ').map(Number);
        if(!(raw[0]>0 && raw[1]>0)) blocked('C++ did not start a cold peak build: '+JSON.stringify(raw));
        await native('DeleteTrackMediaItem',target,media.item);
        media=await make('bridge');
        const source=await native('GetMediaItemTake_Source',media.take);
        const began=await sdk('PCM_Source_BuildPeaks',source,0);
        same(began,raw[0],'same cold build start');
        await until(()=>sdk('PCM_Source_BuildPeaks',source,1),value=>value===0,'build completes');
        const finished=await sdk('PCM_Source_BuildPeaks',source,2);
        same(finished,raw[2],'same native finish result');
        const peaks=await resourceMethod(mode,source,'GetPeakInfo',{channels:1,rate:40,points:8});
        same(peaks.points,raw[1],'same point count from the original take');
        check(peaks.max.some(value=>value>.08),'actual waveform available');
        return {suffix,began,finished,points:peaks.points};
      } finally {
        if(media) await native('DeleteTrackMediaItem',target,media.item);
        await native('SetMediaTrackInfo_Value',target,'B_SHOWINTCP',shown);
      }
    });

  for (const fileBacked of [false,true]) await probe(
    'windows-audit-borrowed-midi-peaks-'+(fileBacked?'file':'embedded'),['PCM_Source_BuildPeaks'],
    'Compares native peak-build return values and MIDI note peaks before and after releasing a duplicate.',async (sdk,mode,record)=>{
      let item;
      try {
        if (fileBacked) {
          const bytes=[77,84,104,100,0,0,0,6,0,0,0,1,0,96,77,84,114,107,0,0,0,12,
            0,144,60,100,96,128,60,0,0,255,47,0];
          await reaper.fs.writeBinary('peak-note.mid',Uint8Array.from(bytes),{overwrite:true});
          ({item}=await audioTake(target,false,'peak-note.mid',1,
            (_,path)=>native('PCM_Source_CreateFromFileEx',path,true)));
        } else {
          item=await native('CreateNewMIDIItemInProj',target,0,1,false);
          const take=await native('GetActiveTake',item);
          check(await native('MIDI_InsertNote',take,false,false,0,480,0,60,100,false),'created a MIDI note');
        }
        const take=await native('GetActiveTake',item);
        const source=await native('GetMediaItemTake_Source',take);
        const result=await reference('probe-audit-build-borrowed midi');
        if(!result.startsWith('[')) blocked('Could not open the stock MIDI source and an independent SDK duplicate.');
        const [file,original,duplicate,before,copied,after]=JSON.parse(result);
        const evidence={file,original,duplicate,before,copied,after};
        if(Boolean(file)!==fileBacked || before[1]===0 || before[2]===0)
          blocked('C++ fixture did not expose the requested MIDI source and note peaks: '+JSON.stringify(evidence));
        same(after,before,'original MIDI note peaks survive the build and copy release');
        if(original!==0 || duplicate!==0 || JSON.stringify(copied)!==JSON.stringify(before))
          blocked('C++ MIDI behavior needs a different lifetime contract: '+JSON.stringify(evidence));
        try { same(await sdk('PCM_Source_BuildPeaks',source,0),original,'same no-build return'); }
        catch(error) { throw Error('C++ MIDI result '+JSON.stringify(evidence)+'. Bridge '+error.code+' '+error.message); }
        const current=(await native('GetMediaItemTake_Source',take));
        same(current,source,'bridge preserves the original take source');
        return evidence;
      } finally { if(item) await native('DeleteTrackMediaItem',target,item); }
    });

  for (const variant of ['section','section-reverse','section-nested','section-deep','section-nine','section-twelve','section-thirteen','section-sixteen',
    'section-seventeen','section-seventeen-release','section-eighteen','section-eighteen-release',
    'section-nineteen','section-nineteen-release','section-overdepth','section-state-write','wavpack']) await probe(
    'windows-audit-evidence-borrowed-peak-'+variant,[variant==='section-state-write'?'SetItemStateChunk':'PCM_Source_BuildPeaks'],
    variant==='section-state-write'?'Checks the SDK return value and nine resulting SECTION layers.':
      'Checks SECTION depth or compares a cold peak build and actual waveform with the C++ SDK.',async (sdk,mode,record)=>{
      const section=variant!=='wavpack', reversed=variant==='section-reverse';
      const checkState=variant==='section-state-write';
      const overdepth=variant==='section-overdepth'||checkState;
      const extendedDepth={'section-nine':9,'section-twelve':12,'section-thirteen':13,'section-sixteen':16,
        'section-seventeen':17,'section-seventeen-release':17,'section-eighteen':18,'section-eighteen-release':18,
        'section-nineteen':19,'section-nineteen-release':19}[variant];
      const depth=extendedDepth??(checkState?9:overdepth?20:variant==='section-deep'?8:variant==='section-nested'?2:section?1:0);
      const nested=depth>1;
      const extraLayers=Array.from({length:Math.max(0,depth-2)},(_,i)=>[0,.25,Number(Boolean(extendedDepth)&&i%3===0)]);
      const original=section?await reaper.fs.readBinary('sdk-peak-section.wav'):null;
      const shown=await native('GetMediaTrackInfo_Value',target,'B_SHOWINTCP');
      let media;
      const deleteMedia=async()=>{
        if(!media) return;
        if(depth>=13) same(await reference('probe-audit-build-borrowed discard'),'1','clean up the deep fixture item');
        else if(await native('ValidatePtr2',0,media.item,'MediaItem*')) await native('DeleteTrackMediaItem',target,media.item);
        media=null;
      };
      const make=async label=>{
        const name=`sdk-peaks-${variant}-${mode}-${label}.${section?'wav':'wv'}`;
        if(original) await reaper.fs.writeBinary(name,original,{overwrite:true});
        media=await audioTake(target,false,name,.5);
        if(depth>=13) {
          const installed=(await reference('probe-audit-build-borrowed prepare '+depth)).trim().split(/\s+/).map(Number);
          if(installed[1]!==depth || (installed[0]!==1 && depth<16))
            blocked('C++ could not load all SECTION layers: '+JSON.stringify(installed));
          if(label==='direct') return null;
          const owner=await native('GetTrack',0,1);
          media.item=await native('GetTrackMediaItem',owner,0);
          media.take=await native('GetActiveTake',media.item);
          return native('GetMediaItemTake_Source',media.take);
        }
        if (section) {
          const data=(await native('GetItemStateChunk',media.item,null,65536,false)).out.strNeedBig;
          const wrap=(source,offset,length,reverse)=>
            `<SOURCE SECTION\nLENGTH ${length}\nSTARTPOS ${offset}\nMODE ${reverse?2:0}\nOVERLAP 0.01\n${source}\n>`;
          const chunk=data.replace(/([ \t]*)(<SOURCE WAVE[\s\S]*?\n[ \t]*>)/,(_,indent,wav)=>{
            let wrapped=nested?wrap(wrap(wav,.0625,.375,true),.0625,.25,false):wrap(wav,.125,.25,reversed);
            for(const [offset,length,reverse] of extraLayers) wrapped=wrap(wrapped,offset,length,reverse);
            return indent+wrapped;
          });
          check(chunk!==data,'built SECTION fixture');
          check(await (checkState?sdk:native)('SetItemStateChunk',media.item,chunk,false),'actual SECTION source');
          if (overdepth || extendedDepth) {
            const actual=(await native('GetItemStateChunk',media.item,null,65536,false)).out.strNeedBig;
            same((actual.match(/<SOURCE SECTION/g)||[]).length,depth,'REAPER loaded all nesting layers before the guard check');
          }
          media.take=await native('GetActiveTake',media.item);
        }
        return native('GetMediaItemTake_Source',media.take);
      };
      try {
        await native('SetMediaTrackInfo_Value',target,'B_SHOWINTCP',0);
        if(overdepth) {
          const source=await make('bridge');
          if(checkState) return {depth,applied:true};
          const error=await sdk('PCM_Source_BuildPeaks',source,0).then(()=>null,e=>e);
          check(error?.code==='INVALID_ARGUMENT' && error.message.includes('SECTION chain'),
            'bridge applies the SECTION depth limit before starting a build');
          record('PCM_Source_BuildPeaks',[source,0],error.code);
          return {depth,limited:true};
        }
        if(variant.endsWith('-release')) {
          const source=await make('bridge');
          check(await sdk('PCM_Source_BuildPeaks',source,0)>0,'deep cold build is active');
          const release=()=>mode==='call'?reaper.native.release(source):reaper.native.run('return globalThis.release(input)',source);
          await release();
          const error=await sdk('PCM_Source_BuildPeaks',source,1).then(()=>null,e=>e);
          check(error?.code==='INVALID_ARGUMENT' && error.message.includes('peak build phase'),'released copy has no active build');
          same((await native('GetMediaSourceType',source,null,64)).out.typebufOut,'SECTION','original section is still available');
          return {depth,released:true,original:'SECTION'};
        }
        await make('direct');
        const expected=JSON.parse(await reference('probe-audit-build-borrowed details'));
        const [begin,finish,format,independent,hasSection,offset,length,reverse,expectedPeaks,expectedMin,layers]=expected;
        if(!(begin>0 && expectedPeaks.some(value=>value>.01) && independent))
          blocked('C++ cold build or independent duplicate unavailable: '+JSON.stringify(expected));
        same(Boolean(hasSection),section,'C++ source variant');
        if(section) {
          const expectedLayers=nested?extraLayers.slice().reverse().concat([[.0625,.25,0],[.0625,.375,1]]):
            [[.125,.25,Number(reversed)]];
          same(layers,expectedLayers,'C++ section layers');
          const descending=expectedLayers.reduce((sum,layer)=>sum+layer[2],0)%2===1;
          check(descending ? expectedPeaks[0]>expectedPeaks.at(-1) : expectedPeaks[0]<expectedPeaks.at(-1),
            'C++ waveform follows the section direction');
        }
        await deleteMedia();
        const source=await make('bridge');
        let started;
        try { started=await sdk('PCM_Source_BuildPeaks',source,0); }
        catch(error) {
          throw Error('C++ cold build returned '+JSON.stringify(expected)+'. Bridge '+error.code+' '+error.message);
        }
        same(started,begin,'cold build starts like C++');
        const phase=async value=>{
          try { return await sdk('PCM_Source_BuildPeaks',source,value); }
          catch(error) { throw Error(`Bridge mode ${value} ${error.code} ${error.message}`); }
        };
        await until(()=>phase(1),result=>result===0,'peak build finished');
        same(await phase(2),finish,'same finalization result');
        const peaks=await resourceMethod(mode,source,'GetPeakInfo',{channels:1,rate:40,points:8,includeMin:!section});
        same(peaks.points,expectedPeaks.length,'matching waveform extent');
        for(const [i,peak] of expectedPeaks.entries()) near(peaks.max[i],peak,'same waveform peak',2e-6);
        for(const [i,peak] of expectedMin.entries()) near(peaks.min[i],peak,'same waveform minimum',2e-6);
        return {format,begin,finish,independent:Boolean(independent),offset,length,reversed:Boolean(reverse),layers,peaks:peaks.max};
      } finally {
        await deleteMedia();
        await native('SetMediaTrackInfo_Value',target,'B_SHOWINTCP',shown);
      }
    });

  for (const reclaim of [false,true]) await probe(
    reclaim?'windows-audit-borrowed-peak-reclaim':'windows-audit-borrowed-peak-release',['PCM_Source_BuildPeaks'],
    reclaim?'Removes seventeen take owners and checks that stale builds do not consume the live quota.':
      'Releases an active peak build with a live and a stale borrowed source.',async(sdk,mode)=>{
      const original=await reaper.fs.readBinary('source.wav');
      const shown=await native('GetMediaTrackInfo_Value',target,'B_SHOWINTCP');
      const release=source=>mode==='call'?reaper.native.release(source):reaper.native.run('return globalThis.release(input)',source);
      let media,source;
      const start=async index=>{
        const filename=`sdk-peak-lifecycle-${mode}-${index}.wav`;
        await reaper.fs.writeBinary(filename,original,{overwrite:true});
        media=await audioTake(target,false,filename,.5);
        source=await native('GetMediaItemTake_Source',media.take);
        check(await sdk('PCM_Source_BuildPeaks',source,0)>0,'started a cold borrowed build');
      };
      const remove=async()=>{
        check(await native('DeleteTrackMediaItem',target,media.item),'removed the take owner');
        media=null;
      };
      try {
        await native('SetMediaTrackInfo_Value',target,'B_SHOWINTCP',0);
        if(reclaim) {
          for(let index=0;index<17;++index) {
            await start(index);
            await remove();
          }
          await release(source);
          return {started:17,releasedLast:true};
        }
        await start('live');
        await release(source);
        same((await native('GetMediaSourceType',source,null,64)).out.typebufOut,'WAVE','live source remains available');
        await remove();
        await start('stale');
        await remove();
        await release(source);
        same(await native('GetMediaSourceType',source,null,64).then(()=>null,error=>error.code),'INVALID_HANDLE','borrowed source is stale');
        same(await release(source).then(()=>null,error=>error.code),'INVALID_HANDLE','released build is gone');
        return {releasedLive:true,releasedStale:true};
      } finally {
        if(source) await release(source).catch(()=>{});
        if(media && await native('ValidatePtr2',0,media.item,'MediaItem*')) await remove();
        await native('SetMediaTrackInfo_Value',target,'B_SHOWINTCP',shown);
      }
    });

  await probe('windows-audit-evidence-master-fx-preset',['TrackFX_GetPreset'],
    'Compares the real preset on the master monitoring FX chain and its truncated output.',async sdk=>{
      const master=await native('GetMasterTrack',0);
      const added=await native('TrackFX_AddByName',master,'ReaEQ (Cockos)',true,-1);
      if(added<0) blocked('ReaEQ was unavailable on the master monitoring chain.');
      const fx=added|0x1000000;
      try {
        const indexed=await native('TrackFX_GetPresetIndex',master,fx,null);
        const total=indexed.out.numberOfPresetsOut;
        if(total>0) await native('TrackFX_SetPresetByIndex',master,fx,0);
        const title=(await native('TrackFX_GetPreset',master,fx,null,256)).out.presetnameOut;
        if(!title) blocked('Monitoring chain did not expose a named preset ('+total+' choices).');
        const rows=[];
        for(const capacity of [256,6]) {
          const value=await auditValue('trackfx',1,capacity,'GetPreset:'+fx+':0',
            ()=>sdk('TrackFX_GetPreset',master,fx,null,capacity),'presetnameOut',true);
          same(value.text,title.slice(0,capacity-1),'actual monitoring preset text');
          rows.push({capacity,text:value.text});
        }
        return {fx,rows};
      } finally { await native('TrackFX_Delete',master,fx); }
    });

  await probe('windows-audit-evidence-vst3-preset-file',['TrackFX_GetPreset'],
    'Loads a real VST3 preset file in the isolated FX chain and checks for the native factory path.',async (sdk,mode)=>{
      const fx=await native('TrackFX_AddByName',target,'VST3:ysfx-s FX',false,-1);
      if(fx<0) blocked('No isolated Windows VST3 fixture loaded.');
      try {
        const state=await native('TrackFX_GetNamedConfigParm',target,fx,'vst_chunk',null,65536);
        const encoded=state.out.bufOutNeedBig??'';
        let data;
        try { data=Uint8Array.from(atob(encoded),character=>character.charCodeAt(0)); }
        catch { blocked('The loaded VST3 did not expose an SDK-readable preset chunk.'); }
        if(data.length<16) blocked('The fixture did not return a VST3 component state.');
        const source=new DataView(data.buffer);
        const length=source.getUint32(0,true);
        if(!length || source.getUint32(4,true)!==1 || length+16!==data.length || data.slice(8+length).some(Boolean))
          blocked('The test plug-in does not use the expected single-component state layout.');
        const identity=await native('TrackFX_GetNamedConfigParm',target,fx,'fx_ident',null,4096);
        const classID=identity.out.bufOutNeedBig?.match(/\{([A-Fa-f0-9]{32})$/)?.[1];
        check(classID,'real component class identifier');
        const componentOffset=48, listOffset=componentOffset+length;
        const preset=new Uint8Array(listOffset+28);
        const binary=new DataView(preset.buffer);
        const writeText=(offset,text)=>preset.set(new TextEncoder().encode(text),offset);
        writeText(0,'VST3');
        binary.setUint32(4,1,true);
        writeText(8,classID);
        binary.setBigUint64(40,BigInt(listOffset),true);
        preset.set(data.slice(8,8+length),componentOffset);
        writeText(listOffset,'List');
        binary.setUint32(listOffset+4,1,true);
        writeText(listOffset+8,'Comp');
        binary.setBigUint64(listOffset+12,BigInt(componentOffset),true);
        binary.setBigUint64(listOffset+20,BigInt(length),true);
        const name='sdk-043-'+mode+'.vstpreset';
        await reaper.fs.writeBinary(name,preset,{overwrite:true});
        check(await native('TrackFX_SetPreset',target,fx,directory+'/'+name),'load actual VST3 preset file');
        const value=await auditValue('trackfx',0,2048,'GetPreset:'+fx+':0',
          ()=>sdk('TrackFX_GetPreset',target,fx,null,2048),'presetnameOut',true);
        if(!value.text.toLowerCase().endsWith('/'+name) && !value.text.toLowerCase().endsWith('\\'+name))
          blocked('REAPER accepted the preset file but did not return its full path. '+JSON.stringify({bytes:preset.length,text:value.text}));
        const truncated=await auditValue('trackfx',0,24,'GetPreset:'+fx+':0',
          ()=>sdk('TrackFX_GetPreset',target,fx,null,24),'presetnameOut',true);
        same(truncated.text,value.text.slice(0,23),'same native truncation for the file path');
        return {file:name,bytes:preset.length,text:value.text,short:truncated.text};
      } finally { await native('TrackFX_Delete',target,fx); }
    });

  await probe('windows-audit-evidence-vst3-exported-preset',['TrackFX_GetPreset'],
    'Exports and reloads a host-generated VST3 preset inside the isolated profile.',async (sdk,mode)=>{
      const test='windows-audit-evidence-vst3-exported-preset';
      const fx=await native('TrackFX_AddByName',target,'VST3:ysfx-s FX',false,-1);
      if(fx<0) blocked('The isolated Windows VST3 fixture did not load.');
      const step=test+' '+mode+' export';
      const filename='sdk-042-export-'+mode+'.vstpreset';
      try {
        await reaper.fs.writeText('sdk-current.txt',step,{overwrite:true});
        await native('TrackFX_Show',target,fx,3);
        const file=await until(()=>reaper.fs.readBinary(filename).catch(()=>null),bytes=>bytes?.length>48,
          'host wrote a VST3 preset',80).catch(()=>null);
        if(!file) {
          const ui=await reaper.fs.readText('sdk-ui.json').then(JSON.parse,()=>({}));
          const observed=Object.fromEntries(Object.entries(ui.events??{}).filter(([key])=>key.startsWith(step)));
          blocked('No exported preset. '+JSON.stringify({observed,windows:ui.windows?.map(window=>window.title)}));
        }
        same(String.fromCharCode(...file.slice(0,4)),'VST3','preset emitted by the host');
        await reaper.fs.writeText('sdk-current.txt',test+' '+mode,{overwrite:true});
        check(await native('TrackFX_SetPreset',target,fx,directory+'/'+filename),'host accepts its exported preset file');
        const value=await auditValue('trackfx',0,2048,'GetPreset:'+fx+':0',
          ()=>sdk('TrackFX_GetPreset',target,fx,null,2048),'presetnameOut',true);
        if(!value.text.toLowerCase().endsWith('.vstpreset'))
          blocked('Host reloaded the preset but returned no factory path. '+JSON.stringify({size:file.length,result:value.text}));
        return {bytes:file.length,text:value.text};
      } finally {
        await native('TrackFX_Show',target,fx,2);
        await native('TrackFX_Delete',target,fx);
      }
    });

  for(const [kind,sentinel] of [['unknown',-101010110],['full',-101010111]]) for(const subject of ['direct','bridge']) {
    const test='windows-audit-evidence-disk-'+kind+'-'+subject;
    await probe(test,['update_disk_counters'],
      'Reports one disk-write sentinel during actual track recording and observes REAPER’s warning.',async (sdk,mode,record)=>{
        const source=await native('PCM_Source_CreateFromFile',directory+'/source.wav');
        const warning=async()=>{
          const ui=await reaper.fs.readText('sdk-ui.json').then(JSON.parse,()=>({}));
          return ui.events?.[test+' '+mode+':writeError'];
        };
        try {
          await native('SetMediaTrackInfo_Value',track,'I_RECMODE',3);
          await native('SetMediaTrackInfo_Value',track,'I_RECARM',1);
          await native('CSurf_OnRecord');
          const started=await until(()=>native('GetPlayState'),state=>Boolean(state&4),'real track recording starts');
          if(subject==='direct') {
            same(await reference('probe-audit-disk-error '+sentinel),'reported','native SDK reports the sentinel');
            record('update_disk_counters',[0,sentinel],null);
          } else await sdk('update_disk_counters',0,sentinel);
          const observed=await until(warning,Boolean,'REAPER showed a real disk error warning');
          check(observed.title && observed.texts.length,'actual warning contains the diagnostic');
          return {sentinel,subject,started,warning:observed};
        } finally {
          if(await native('GetPlayState')&4) await native('OnStopButton');
          await native('SetMediaTrackInfo_Value',track,'I_RECARM',0);
          await native('PCM_Source_Destroy',source);
        }
      });
  }

  await probe('windows-audit-evidence-insert-section-flags',['InsertMediaSection'],
    'Compares the resulting source type, extent, pitch and loop flag under native insertion flags.',async sdk=>{
      const rows=[];
      for(const [mode,start,end,pitch] of [[128,.25,.75,-7],[256,.25,.75,0],[8192,.25,.75,0],
        [512|(1<<16),.125,.875,0],[4,.25,.75,0],[0,-2,3,0]]) {
        await native('SetOnlyTrackSelected',mode&512?track:target);
        await native('SetEditCurPos',2,false,false);
        await native('GetSet_LoopTimeRange',true,false,2,3.75,false);
        const expected=JSON.parse(await reference('probe-audit-insert-flags '+mode+' '+start+' '+end+' '+pitch));
        if(expected[0]<=0 || expected[1]!==1) blocked('Native host did not insert one item for mode '+mode+'. '+JSON.stringify(expected));
        const status=await sdk('InsertMediaSection',directory+'/source.wav',mode,start,end,pitch);
        const item=await native('GetTrackMediaItem',target,0);
        check(item,'host creates media item on the intended track');
        try {
          const take=await native('GetActiveTake',item);
          const source=await native('GetMediaItemTake_Source',take);
          const actual=[status,await native('CountTrackMediaItems',target),
            await native('GetMediaItemInfo_Value',item,'D_LENGTH'),await native('GetMediaItemInfo_Value',item,'B_LOOPSRC'),
            await native('GetMediaItemTakeInfo_Value',take,'D_STARTOFFS'),await native('GetMediaItemTakeInfo_Value',take,'D_PITCH'),
            (await native('GetMediaSourceType',source,null,32)).out.typebufOut];
          same(actual.slice(0,2),expected.slice(0,2),'host status and item count');
          for(let i=2;i<6;i++) near(actual[i],expected[i],'SDK media property '+i);
          same(actual[6],expected[6],'native source type');
          rows.push({mode,start,end,length:actual[2],loop:actual[3],type:actual[6]});
        } finally { await native('DeleteTrackMediaItem',target,item); }
      }
      return rows;
    });

  for(const [menu,index,automation] of [['track_input',0,0],['track_area',0,0],['track_routing',0,0],
    ['ruler',0,0],['envelope',0,0],['envelope_point',1,0],['envelope_item',1,0]]) {
    const test='windows-audit-evidence-popup-'+menu;
    await probe(test,['ShowPopupMenu'],'Compares the actual native context menu and SDK dismissal.',async (sdk,mode)=>{
      const parent=await native('GetMainHwnd'), context=menu.startsWith('track_')?track:null;
      if(menu.startsWith('envelope')) {
        const env=await native('GetFXEnvelope',track,0,0,true);
        check(env,'real envelope context');
        await native('InsertEnvelopePoint',env,1,.375,0,0,true,true);
        if(menu==='envelope_item') check(await native('InsertAutomationItem',env,-1,2,1)>=0,'selected automation item');
        await native('SetCursorContext',2,env);
      }
      const stage=async part=>{
        const key=test+' '+mode+' '+part;
        await reaper.fs.writeText('sdk-current.txt',key,{overwrite:true});
        return async()=>until(async()=>{
          const state=await reaper.fs.readText('sdk-ui.json').then(JSON.parse,()=>({}));
          return state.events?.[key];
        },v=>v?.class==='#32768','native menu window '+menu);
      };
      const fromSdk=await stage('cpp');
      same(await reference('probe-audit-stock-popup '+menu+' '+index+' '+automation),'returned','direct popup dismissed');
      const expected=await fromSdk();
      const fromBridge=await stage('bridge');
      await sdk('ShowPopupMenu',menu,100,120,parent,context,index,automation);
      const actual=await fromBridge();
      if(expected.items?.length && actual.items?.length) same(actual.items,expected.items,'actual menu entries');
      return {menu,native:true,bridge:true,items:actual.items?.length??null};
    });
  }

  await probe('windows-audit-evidence-menu-hash-snapshot',['Menu_GetHash'],
    'Compares the default menu hash recorded by an actual host customization save.',async sdk=>{
      const control=part=>reference('probe-audit-customize-menu '+part);
      const direct=async size=>JSON.parse(await reference('probe-audit-default-snapshot '+size));
      if(!(await direct(256))[1]) {
        const state=await control('open');
        if(state!=='opened') blocked('Host menu customization command unavailable. '+state);
        try {
          const chosen=await until(()=>control('select'),v=>v!=='no-dialog','native dialog opened');
          if(chosen!=='selected') blocked('Main File selector was unavailable. '+chosen);
          const removed=await control('remove');
          if(removed!=='removed') blocked('Native customization entry unavailable. '+removed);
          const saved=await control('save');
          if(saved!=='saved') blocked('Native Save did not accept the existing customization. '+saved);
        } finally { await control('close'); }
      }
      const rows=[];
      for(const size of [256,7]) {
        const expected=await direct(size);
        const actual=await sdk('Menu_GetHash','Main file',2,null,size);
        same([+actual.returnValue,actual.out.hashOut],expected,'native snapshot flag');
        check(expected[0] && expected[1],'nonempty saved default snapshot');
        rows.push(expected);
      }
      return rows;
    });

  await probe('windows-audit-evidence-take-source-null',['SetMediaItemTake_Source'],
    'Compares the SDK null-source result and confirms the previously held source is unchanged.',async sdk=>{
      const expected=JSON.parse(await reference('probe-audit-null-take-source direct'));
      const item=await native('AddMediaItemToTrack',target);
      const take=await native('AddTakeToMediaItem',item);
      try {
        const previous=await native('GetMediaItemTake_Source',take);
        const result=await sdk('SetMediaItemTake_Source',take,null).then(value=>({value}),error=>({error:error.code}));
        const current=await native('GetMediaItemTake_Source',take);
        const actual=[+result.value,+(handle(current)===handle(previous)),+Boolean(current)];
        same(actual,expected,'native null source handling');
        return {native:expected,bridge:actual};
      } finally { await native('DeleteTrackMediaItem',target,item); }
    });

  await probe('windows-audit-evidence-undo-alternate-directions',['Undo_SetCurPos'],
    'Creates divergent native redo branches and compares both signed SDK directions and final track state.',async (sdk,mode)=>{
      const refs=step=>reference('probe-audit-undo-preferences '+step);
      same(await refs('open'),'opened','native undo preferences');
      same(await refs('page'),'selected','undo preferences page');
      const flag=await refs('enable');
      if(flag!=='enabled') blocked('Undo branch preference unavailable. '+flag);
      const snapshot=async()=>[await native('Undo_GetCurEntry',0),await native('Undo_CanRedo2',0)??''];
      const set=async(name,volume)=>{
        const live=await native('GetTrack',0,1);
        await native('Undo_BeginBlock2',0);
        await native('SetMediaTrackInfo_Value',live,'D_VOL',volume);
        await native('Undo_EndBlock2',0,'SDK39 '+mode+' '+name,1);
      };
      await set('fork',.25);
      const fork=await native('Undo_GetCurEntry',0);
      await set('first',.5);
      check(await native('Undo_DoUndo2',0)>0,'native undo to fork');
      same(await native('Undo_GetCurEntry',0),fork,'undo returned to fork');
      same(await native('GetMediaTrackInfo_Value',await native('GetTrack',0,1),'D_VOL'),.25,'fork value restored');
      await set('second',.75);
      check(await native('Undo_DoUndo2',0)>0,'return from the second path to the branch point');
      same(await native('Undo_GetCurEntry',0),fork,'actual fork after editing both redo paths');
      const count=await native('Undo_GetNumEntries',0);
      const alternate=[];
      for(let index=0;index<count;index++) {
        if(await native('Undo_IsEntryAltTree',0,index)) alternate.push(index);
      }
      if(!alternate.length) blocked('The host did not retain the alternate undo branch.');
      const index=alternate.includes(fork)?fork:alternate[0];
      const ref=async direction=>JSON.parse(await reference('probe-audit-undo-branch '+index+' '+direction));
      const first=await ref(1), second=await ref(-1);
      check(first[1] && second[1] && first[1]!==second[1],'native SDK switches between two distinct redo branches');
      await sdk('Undo_SetCurPos',0,index,1);
      same(await snapshot(),first,'positive selector matches next native branch');
      await sdk('Undo_SetCurPos',0,index,-1);
      same(await snapshot(),second,'negative selector matches previous native branch');
      check(await native('Undo_DoRedo2',0)>0,'active branch replays');
      const target=await native('GetTrack',0,1);
      const volume=await native('GetMediaTrackInfo_Value',target,'D_VOL');
      same(volume,second[1].endsWith('first')?.5:.75,'actual volume from selected branch');
      return {fork,index,next:first[1],previous:second[1],volume};
    });

  await probe('windows-audit-evidence-undo-two-step-fork',['Undo_SetCurPos'],
    'Creates three native redo paths with two edits each and verifies both branch selectors.',async sdk=>{
      const prefs=part=>reference('probe-audit-undo-preferences '+part);
      same(await prefs('open'),'opened','native undo preferences');
      same(await prefs('page'),'selected','native undo options');
      if(await prefs('enable')!=='enabled') blocked('Could not check the host multiple redo paths option.');
      const section=await native('SectionFromUniqueID',0);
      const history=await native('kbd_getTextFromCmd',40072,section);
      if(/undo history/i.test(history||'')) await native('Main_OnCommand',40072,0);
      const data=await reference('probe-audit-raw-undo-fork two-steps');
      if(!data.startsWith('[')) blocked('C++ could not construct the fork. '+data);
      const [fork,restored,initial,entries]=JSON.parse(data);
      same(restored,.25,'real project state restored to the fork');
      const candidate=entries.find(([,children])=>children>=2);
      if(!candidate) blocked('C++ three-way fork has no second alternate. '+data);
      const [index]=candidate;
      const raw=direction=>reference('probe-audit-undo-branch '+index+' '+direction).then(JSON.parse);
      const next=await raw(1), previous=await raw(-1);
      check(next[1] && previous[1] && next[1]!==previous[1],'positive and negative select different redo routes');
      const state=async()=>[await native('Undo_GetCurEntry',0),await native('Undo_CanRedo2',0)??''];
      await sdk('Undo_SetCurPos',0,index,1);
      same(await state(),next,'next alternate branch matches C++');
      await sdk('Undo_SetCurPos',0,index,-1);
      same(await state(),previous,'previous alternate branch matches C++');
      check(await native('Undo_DoRedo2',0)>0,'actual selected branch replays');
      const volume=await native('GetMediaTrackInfo_Value',await native('GetTrack',0,1),'D_VOL');
      same(volume,{'SDK41 branch A':.5,'SDK41 branch B':.625,'SDK41 branch C':.75}[previous[1]],'actual selected branch state');
      return {fork,initial,next:next[1],previous:previous[1],volume};
    });

  await probe('windows-audit-evidence-extstate-reopened',['SetProjExtState'],
    'Saves an inactive project and reopens it in a separate tab to verify persisted state.',async (sdk,mode)=>{
      const api='SetProjExtState', section='REAWEB_039_PERSIST';
      const background=(await native('EnumProjects',1,null,0)).returnValue;
      const current=(await native('EnumProjects',-1,null,0)).returnValue;
      check(background && handle(background)!==handle(current),'actual inactive tab');
      const tag='SDK39-'+mode+'-inactive';
      check(await sdk(api,background,section,'KEEP',tag)>0,'write inactive state');
      check(await sdk(api,background,section,'REMOVE','temporary')>0,'write key before delete');
      await sdk(api,background,section,'REMOVE',null);
      const values=JSON.parse(await reference('probe-audit-persist-extstate '+mode));
      same(values.slice(0,5),[1,1,1,tag,0],'native reopen finds persistent key and omitted deletion');
      check(values[5].endsWith('sdk-039-extstate-'+mode+'.rpp'),'actually reopened the saved file');
      check((await reaper.fs.readText('sdk-039-extstate-'+mode+'.rpp')).includes(tag),'saved project contains the state');
      return {savedWhileInactive:true,reopened:true,persisted:tag,removed:true};
    });

  await probe('windows-audit-evidence-sink-factory-modes',['PCM_Sink_Create'],
    'Writes actual stereo WAVE, FLAC and MP3 using default and explicit configurations and compares native files.',async (sdk,mode)=>{
      const results=[];
      const buffer=Array.from({length:2048},(_,i)=>(i%64-32)/64);
      for(const [codec,tag,peaks] of [['default',null,false],['wav','evaw',true],['flac','calf',false],['mp3','l3pm',false]]) {
        const expected=JSON.parse(await reference('probe-audit-sink-factory '+codec+' '+Number(peaks)));
        if(!expected) blocked('Native writer unavailable for '+codec);
        const name='sdk-039-bridge-'+codec+'-'+mode+'.'+(codec==='default'?'wav':codec);
        const cfg=tag?Array.from(new TextEncoder().encode(tag)):null;
        const sink=await sdk('PCM_Sink_Create',directory+'/'+name,cfg,cfg?.length??0,2,48000,peaks);
        check(sink,'SDK sink opens '+codec);
        try {
          const method=(...args)=>native('method',sink,...args);
          for(let i=0;i<8;i++) await method('WriteDoubles',[buffer,Array(2048).fill(.125)],2048,2,0,1);
        } finally { await reaper.native.release(sink); }
        const direct=Array.from(await reaper.fs.readBinary(expected[0]));
        const actual=Array.from(await reaper.fs.readBinary(name));
        check(actual.length>100 && direct.length===actual.length,'same nonempty file size');
        if(codec==='default' || codec==='wav') same(hashBytes(await waveData(name)),hashBytes(await waveData(expected[0])),'identical WAVE audio payload');
        const source=await native('PCM_Source_CreateFromFile',directory+'/'+name);
        const control=await native('PCM_Source_CreateFromFile',directory+'/'+expected[0]);
        try {
          check(source && control,'native decoder accepts both written files');
          const scan=async s=>[await native('GetMediaSourceNumChannels',s),await native('GetMediaSourceSampleRate',s),
            (await native('GetMediaSourceLength',s,null)).returnValue,
            (await native('GetMediaSourceType',s,null,64)).out.typebufOut];
          const state=await scan(source);
          same(state,await scan(control),'native decoder sees the same audio characteristics');
          same(state.slice(0,2),[2,48000],'actual stereo 48k file');
          check(state[2]>0,'actual audio duration');
          results.push({codec,peaks,bytes:actual.length,decoded:state});
        } finally {
          if(source) await native('PCM_Source_Destroy',source);
          if(control) await native('PCM_Source_Destroy',control);
        }
      }
      return results;
    });

  await probe('windows-audit-evidence-inactive-project-metadata',
    ['GetProjectName','GetProjectPathEx','GetProjExtState','GetSetProjectAuthor','SetProjExtState'],
    'Compares SDK metadata calls in a real open inactive project and checks foreground isolation.', async (sdk,_mode)=>{
      const ref=async(step,size=512)=>JSON.parse(await reference('probe-audit-inactive-project '+step+' '+size));
      const current=async()=>{const p=await native('EnumProjects',-1,null,0);return p.returnValue??p;};
      const foreground=await current();
      const tab=await native('EnumProjects',1,null,0);
      const other=tab.returnValue??tab;
      check(other && handle(other)!==handle(foreground),'open inactive project handle');
      same(await reference('probe-audit-inactive-project seed 512'),'1','native seed keeps foreground selected');
      const observed={};
      const test=async(api,verify)=>{
        try { observed[api]={pass:true,observed:await verify()}; }
        catch(error) { observed[api]={pass:false,error:[error.code,error.message].filter(Boolean).join(' ')}; }
      };
      for(const [api,kind,suffix] of [['GetProjectName','name','sdk-03103-inactive-audit'],
        ['GetProjectPathEx','path','background-recording']]) {
        await test(api,async()=>{
          const sizes=[512,10], rows=[];
          for(const size of sizes) {
            const expected=(await ref(kind,size))[1];
            const result=await sdk(api,other,null,size);
            same(result.out.bufOut,expected,'inactive '+kind+' output bytes');
            if(size===512) check(expected.includes(suffix),'distinct inactive '+kind+' fixture: '+expected);
            rows.push({size,text:result.out.bufOut});
          }
          return rows;
        });
      }
      const section='REA_WEB_SDK_038', key='VALUE';
      await test('GetProjExtState',async()=>{
        const rows=[];
        for(const [kind,label,size] of [['state',key,512],['state',key,7],['missing','MISSING',512]]) {
          const expected=await ref(kind,size);
          const result=await sdk('GetProjExtState',other,section,label,null,size);
          same([result.returnValue,result.out.valOutNeedBig],expected,'inactive state read');
          rows.push(expected);
        }
        check(rows[0][0]>0 && rows[0][1].startsWith('sdk background') && rows[2][0]===0,'present and missing key');
        return rows;
      });
      await test('GetSetProjectAuthor',async()=>{
        const api='GetSetProjectAuthor';
        const expected=(await ref('set-author'))[1];
        same(await reference('probe-audit-inactive-project seed 512'),'1','restore original values');
        await sdk(api,other,true,expected,512);
        const rows=[];
        for(const size of [512,12]) {
          const result=await sdk(api,other,false,null,size);
          same(result.out.author,(await ref('author',size))[1],'actual SDK author contents');
          rows.push(result.out.author);
        }
        same(rows[0],expected,'author write committed on inactive tab');
        check((await native(api,0,false,null,512)).out.author!==expected,'foreground author unchanged');
        return rows;
      });
      await test('SetProjExtState',async()=>{
        const api='SetProjExtState';
        const [updated]=await ref('set-state');
        same(await reference('probe-audit-inactive-project seed 512'),'1','restore original project state');
        same(await sdk(api,other,section,key,'sdk revised background state'),updated,'C++ state size after write');
        same((await ref('state'))[1],'sdk revised background state','direct state readback');
        const [byKey]=await ref('delete-key');
        await sdk(api,other,section,key,'sdk revised background state');
        same(await sdk(api,other,section,key,null),byKey,'null value deletes key');
        same((await ref('state'))[0],0,'deleted key absent');
        await sdk(api,other,section,'EXTRA','second key');
        await sdk(api,other,section,key,'first key');
        const [bySection]=await ref('delete-section');
        await sdk(api,other,section,'EXTRA','second key');
        await sdk(api,other,section,key,'first key');
        same(await sdk(api,other,section,null,null),bySection,'null key clears the section');
        same((await ref('other-key'))[0],0,'second key gone');
        same((await ref('foreground'))[1],'foreground','foreground section untouched');
        return {updated,byKey,bySection};
      });
      same(handle(await current()),handle(foreground),'current project never changed');
      return observed;
    });

  await probe('windows-audit-evidence-save-options',['Main_SaveProjectEx'],
    'Compares project filename updates and the precedence of track template options with C++.',async sdk=>{
      await native('SetOnlyTrackSelected',track);
      const envelope=await native('GetFXEnvelope',track,0,0,true);
      check(envelope?.handle && await native('InsertEnvelopePoint',envelope,.25,.5,0,0,false,false),'template contains a real envelope');
      const original='sdk-03103-private-base.rpp';
      const name=async()=>(await native('EnumProjects',-1,null,4096)).out.projfnOutOptional.split(/[\\/]/).at(-1);
      const structure=text=>['REAPER_PROJECT','TRACK','ITEM','PARMENV'].map(tag=>
        (text.match(new RegExp('^\\s*<'+tag+'(?:[ \\r\\n]|$)','gm')) ?? []).length);
      const project=await native('EnumProjects',-1,null,0);
      const owner=project.returnValue ?? project;
      const rows=[];
      await native('Main_SaveProjectEx',0,directory+'/'+original,8);
      try {
        for(const flags of [0,2,4,6,8,10,12,14,9,11,13,15]) {
          const template=(flags&1)!==0;
          const output='sdk-03103-save-'+flags+(template?'.RTrackTemplate':'.rpp');
          const [control,retargeted]=JSON.parse(await reference('probe-audit-save-options '+flags));
          await sdk('Main_SaveProjectEx',owner,directory+'/'+output,flags);
          const actual=structure(await reaper.fs.readText(output));
          same(actual,structure(await reaper.fs.readText(control)),'same project/template structure at flags '+flags);
          const current=await name();
          same(current===output,Boolean(retargeted),'same new project filename at flags '+flags);
          same(Boolean(actual[0]),!template,'native project or selected tracks template');
          if(template) check(actual[1]===1 && Boolean(actual[2])===Boolean(flags&2) &&
            Boolean(actual[3])===Boolean(flags&4),'template media and envelope flags');
          rows.push({flags,retargeted:Boolean(retargeted),structure:actual});
          if(retargeted) await native('Main_SaveProjectEx',0,directory+'/'+original,8);
        }
        return rows;
      } finally { await native('Main_SaveProjectEx',0,directory+'/'+original,8); }
    });

  await probe('windows-audit-evidence-master-fx-user-file',['TrackFX_GetUserPresetFilename'],
    'Compares the bounded user preset filename through a real master hardware-output FX chain.',async sdk=>{
      const master=await native('GetMasterTrack',0), api='TrackFX_GetUserPresetFilename';
      const index=await native('TrackFX_AddByName',master,'ReaEQ',true,-1);
      if(index<0) blocked('Host did not load ReaEQ in the master output chain.');
      const encoded=index|0x1000000;
      try {
        same(await native('TrackFX_GetRecCount',master)>0,true,'actual hardware-output chain');
        const observed=[];
        for(const size of [1024,6]) {
          const value=await withTextBuffer(size,buffer=>auditValue('trackfx',1,size,'GetUserPresetFilename:'+encoded+':0:-',
            ()=>sdk(api,master,encoded,buffer,size),'fnOut',false));
          check(value.text.length>0,'actual preset filename');
          observed.push(value.text);
        }
        same(observed[1],observed[0].slice(0,5),'short filename prefix');
        return {index:encoded,full:observed[0],short:observed[1]};
      } finally { await native('TrackFX_Delete',master,encoded); }
    });

  await probe('windows-audit-evidence-osc-pointer-modes',['OscLocalMessageToHost'],
    'Compares real actions from numeric and null OSC pointers and an unmatched address.',async sdk=>{
      const read=()=>native('GetMediaTrackInfo_Value',track,'B_MUTE');
      const write=value=>native('SetMediaTrackInfo_Value',track,'B_MUTE',value);
      const start=await read();
      const modes=[
        ['local','/track/1/mute',1,0,1],
        ['local-zero','/track/1/mute',0,1,0],
        ['local-toggle','/track/1/mute/toggle',null,1,0],
        ['local-unmatched','/sdk-03103/unmatched',1,0,0],
      ];
      const rows=[];
      try {
        for(const [kind,address,value,initial,expected] of modes) {
          await write(initial);
          same(await reference('probe-osc-pattern '+kind),'called','direct invocation');
          same(await read(),expected,'C++ action effect for '+kind);
          await write(initial);
          await sdk('OscLocalMessageToHost',address,value);
          same(await read(),expected,'bridge action effect for '+kind);
          rows.push({kind,value,initial,muted:expected});
        }
        return rows;
      } finally { await write(start); }
    });

  for(const kind of ['read','zoom']) {
    const api='MIDIEditor_'+(kind==='read'?'GetSetting_int':'SetSetting_int');
    await probe('windows-audit-evidence-midi-editor-'+kind,[api],
      'Checks the live MIDI editor settings against C++, including actual horizontal zoom.',async sdk=>{
        await native('SetMediaItemSelected',item,true);
        await native('Main_OnCommand',40153,0);
        try {
          const editor=await until(()=>native('MIDIEditor_GetActive'),Boolean,'active MIDI editor');
          const get=(key)=>native('MIDIEditor_GetSetting_int',editor,key);
          const read=async key=>Number((await reference('probe-audit-sdk-values editstate 0 128 '+key)).split(' ')[1]);
          if(kind==='read') {
            const options=['snap_enabled','default_note_vel','default_note_chan','default_note_len','last_clicked_cc_lane',
              'pixels_per_timebase_unit','timebase_unit','scale_enabled','scale_root','sdk_03103_unknown'];
            const rows=[];
            for(const key of options) {
              const expected=await read(key);
              const value=await sdk(api,editor,key);
              same(value,expected,'C++ setting '+key);
              rows.push([key,value]);
            }
            check(rows[5][1]>0 && [0,1].includes(rows[6][1]),'active editor has populated timebase and zoom');
            same(rows.at(-1)[1],-1,'unknown setting does not resolve');
            return rows;
          }
          const key='pixels_per_timebase_unit';
          const initial=await get(key);
          check(Number.isInteger(initial) && initial>0,'editor has a positive zoom');
          const requested=Math.max(1024,Math.round(initial*.7));
          const direct=(await reference('probe-audit-sdk-values editzoom '+requested+' 128 '+key)).split(' ').map(Number);
          same(direct[0],1,'SDK accepts zoom input');
          check(direct[1]>0 && direct[1]!==initial,'C++ changes viewport scale');
          try {
            same(await sdk(api,editor,key,requested),true,'bridge applies zoom');
            same(await get(key),direct[1],'effective viewport scale matches C++');
            same(await sdk(api,editor,'sdk_03103_unknown',requested),false,'unsupported setter returns false');
            return {initial,requested,actual:direct[1]};
          } finally { await native(api,editor,key,initial); }
        } finally {
          const editor=await native('MIDIEditor_GetActive');
          if(editor) await native('MIDIEditor_OnCommand',editor,2);
        }
      });
  }

  await probe('windows-audit-evidence-midi-editor-scale-text',['MIDIEditor_GetSetting_str'],
    'Compares the scale record and its truncation with C++ in an active MIDI editor.',async sdk=>{
      const toggle=Number(await reference('probe-audit-midi-scale toggle 256'));
      await native('SetMediaItemSelected',item,true);
      await native('Main_OnCommand',40153,0);
      try {
        const editor=await until(()=>native('MIDIEditor_GetActive'),Boolean,'active MIDI editor');
        const active=()=>native('MIDIEditor_GetSetting_int',editor,'scale_enabled');
        if(await active()!==1) {
          if(Number.isInteger(toggle) && toggle>0) await native('MIDIEditor_OnCommand',editor,toggle);
          else if(await reference('probe-audit-midi-scale click 256')!=='clicked') blocked('No key-snap control.');
          await until(active,value=>value===1,'key snap enabled');
        }
        const rows=[];
        for(const [key,capacity] of [['scale',256],['scale',5],['missing_03103',128]]) {
          const result=await withTextBuffer(capacity,buffer=>auditValue('edittext',0,capacity,key,
            ()=>sdk('MIDIEditor_GetSetting_str',editor,key,buffer,capacity),'bufOut',true));
          rows.push({key,capacity,...result});
        }
        check(rows[0].status===1 && /^[0-9A-Za-z]{12}$/.test(rows[0].text),'real editor scale record '+JSON.stringify(rows[0]));
        same(rows[2].status,0,'unsupported setting returns false');
        return rows;
      } finally {
        const editor=await native('MIDIEditor_GetActive');
        if(editor) await native('MIDIEditor_OnCommand',editor,2);
      }
    });

  await probe('windows-audit-evidence-mouse-reset-scope',['SetMouseModifier'],
    'Compares action labels and context-wide and global resets against C++ in the private profile.',async sdk=>{
      const drag='MM_CTX_ITEM', click='MM_CTX_ITEM_CLK';
      const read=async (kind,flag)=>(await reference('probe-audit-sdk-text '+kind+' '+flag+' 256')).trim();
      const snapshot=async()=>[await read('mousedrag',0),await read('mousedrag',1),await read('mouse',0)];
      const expected=JSON.parse(await reference('probe-audit-mouse-reset-scope'));
      const observed=[];
      await sdk('SetMouseModifier','-1',-1,'-1');
      const defaults=await snapshot();
      try {
        await sdk('SetMouseModifier',drag,0,'1 m');
        observed.push(await read('mousedrag',0));
        await sdk('SetMouseModifier','Media item left drag',0,'Move item');
        observed.push(await read('mousedrag',0));
        await sdk('SetMouseModifier',drag,1,'1 m');
        await sdk('SetMouseModifier',click,0,'_REAWEBSDKFIXTUREACTION');
        observed.push(await snapshot());
        await sdk('SetMouseModifier',drag,-1,'-1');
        observed.push(await snapshot());
        await sdk('SetMouseModifier','-1',-1,'-1');
        observed.push(await snapshot());
        same(observed,expected,'C++ assignments and both reset scopes');
        same(observed[0],observed[1],'same modifier by SDK ID and display label');
        check(observed[2][2]!==defaults[2],'a custom command was assigned');
        same(observed[3][2],observed[2][2],'context reset keeps other contexts');
        same(observed[3].slice(0,2),defaults.slice(0,2),'context reset restores both flags');
        same(observed[4],defaults,'global reset restores all compared flags');
        return observed;
      } finally { await native('SetMouseModifier','-1',-1,'-1'); }
    });

  await probe('windows-audit-sdk-set-mouse',['SetMouseModifier'],
    'Reads real action and click flags in C++, then restores the original assignment after reset.',async sdk=>{
      const context='MM_CTX_ITEM_CLK';
      const read=async flag=>(await native('GetMouseModifier',context,flag,null,256)).out.actionOut;
      const [before,flags]=await Promise.all([read(0),read(1024)]);
      const readDirect=async flag=>{
        const value=await sdkText(native,'GetMouseModifier',[context,flag],'actionOut','mouse',flag,256);
        return value.text;
      };
      try {
        await sdk('SetMouseModifier',context,0,'40001 c');
        await sdk('SetMouseModifier',context,1024,'3');
        const assigned=await readDirect(0), bits=await readDirect(1024);
        check(/^40001(?: c)?$/.test(assigned),'actual action assignment');
        same(bits,'3','actual no-move and no-select bits');
        await sdk('SetMouseModifier',context,0,'-1');
        const reset=await readDirect(0);
        check(reset!==assigned,'host action changed after reset');
        return {assigned,bits,reset};
      } finally {
        await native('SetMouseModifier',context,0,before);
        if(flags) await native('SetMouseModifier',context,1024,flags);
      }
    });

  await probe('windows-audit-sdk-item-popup',['ShowPopupMenu'],
    'Observes the native item context menu and rejects a track handle in the item context.',async (sdk,mode)=>{
      const parent=await native('GetMainHwnd');
      const wrong=await sdk('ShowPopupMenu','item',100,120,parent,track,0,0).then(()=>null,error=>error.code);
      same(wrong,'INVALID_HANDLE','track handle rejected for an item context');
      await sdk('ShowPopupMenu','item',100,120,parent,item,0,0);
      const event=await until(async()=>{
        const state=await reaper.fs.readText('sdk-ui.json').then(JSON.parse,()=>({}));
        return state.events?.['windows-audit-sdk-item-popup '+mode];
      },v=>v?.class==='#32768','actual host item menu');
      return {context:'item',menuClass:event.class,wrong};
    });

  await probe('windows-audit-sdk-take-source-copy',['SetMediaItemTake_Source'],
    'Replaces a take source with an authorized copy of another take source and checks both after detachment.',async sdk=>{
      const a=await native('AddMediaItemToTrack',target);
      const b=await native('AddMediaItemToTrack',target);
      const from=await native('AddTakeToMediaItem',a);
      const to=await native('AddTakeToMediaItem',b);
      const open=()=>native('PCM_Source_CreateFromFile',directory+'/source.wav');
      const current=object=>native('GetMediaItemTake_Source',object);
      const length=async source=>(await native('GetMediaSourceLength',source,null)).returnValue;
      try {
        const source=await open();
        check(source && await native('SetMediaItemTake_Source',from,source),'owned source transferred into fixture');
        const previous=await native('PCM_Source_CreateFromSimple',{channels:1,rate:8000,samples:Array(800).fill(.25)},null);
        check(previous && await native('SetMediaItemTake_Source',to,previous),'fixture target owns a distinct original');
        const borrowed=await current(from);
        const initial=await length(borrowed);
        const replaced=await length(await current(to));
        check(initial>0 && initial!==replaced,'different old and new sources');
        check(await sdk('SetMediaItemTake_Source',to,borrowed),'duplicate borrowed source');
        const copy=await current(to);
        check(handle(copy) && handle(copy)!==handle(borrowed),'distinct copied source');
        near(await length(copy),initial,'copied duration');
        check(await native('DeleteTrackMediaItem',target,b),'remove copied take');
        near(await length(await current(from)),initial,'original source survives removal of copy');
        return {initial,replaced,independent:true};
      } finally {
        if(await native('ValidatePtr2',0,b,'MediaItem*')) await native('DeleteTrackMediaItem',target,b);
        await native('DeleteTrackMediaItem',target,a);
      }
    });

  for(const [variant,rate,channels] of [['low',800,1],['floor',600,2],['edge',999,8],
    ['subfloor',599,1],['threehundred',300,2],['hundred',100,1],['minflac',1,1]]) await probe(
    `windows-audit-sink-flac-${variant}-peaks`,['PCM_Sink_CreateEx'],
    'Checks an explicit sub-kilohertz FLAC configuration and peak sidecar against the native encoder.',async(sdk,mode)=>{
      const inspect=async name=>JSON.parse(await reference(`probe-audit-sink-flac-low-peaks ${variant} ${name}`));
      const direct=await inspect('direct');
      const peek=async path=>Number(await reference('probe-audit-wide-peaks-size '+path));
      const nativePeaks=await peek(`sdk-direct-${variant}-peaks.flac`);
      if (!direct || direct[0]!=='FLAC' || direct[1]!==rate || direct[2]!==channels || direct[4].length!==16*channels || nativePeaks===0)
        blocked('C++ FLAC encoder did not provide the requested audio with peaks: '+JSON.stringify({direct,nativePeaks}));
      check(direct[4].some(sample=>sample>.2),'native samples are present');
      const filename=`sdk-bridge-flac-${variant}-peaks-${mode}.flac`;
      let sink;
      try { sink=await sdk('PCM_Sink_CreateEx',0,directory+'/'+filename,[99,97,108,102],4,channels,rate,true); }
      catch(error) { throw Error('C++ FLAC result '+JSON.stringify({direct,nativePeaks})+'. Bridge '+error.code+' '+error.message); }
      check(sink?.handle,'FLAC sink opened');
      try {
        const block=Array.from({length:channels},(_,channel)=>Array.from({length:128},(_,i)=>(i%2?.25:-.125)/(channel+1)));
        for(let i=0;i<(rate===1?1:32);++i) await resourceMethod(mode,sink,'WriteDoubles',block,128,channels,0,1);
      } finally { await reaper.native.release(sink); }
      const actual=await inspect(filename);
      same(actual,direct,'same FLAC format and decoded PCM');
      const peakBytes=await peek(filename);
      same(peakBytes,nativePeaks,'same peak sidecar length');
      const [type,sampleRate,channelCount,length,samples]=actual;
      return {type,rate:sampleRate,channels:channelCount,length,peakBytes,samples:samples.length};
    });

  for(const [codec,ext] of [['aiff','aiff'],['caf','caf'],['wv','wv']]) for(const [endpoint,rate,channels] of [
    ['low',1,2],['high',4000000,2],['wide',2000000,129],['midwide',48000,256],['maxwide',48000,512]]) {
    const variant=`${codec}-${endpoint}`;
    await probe(`windows-audit-sink-codec-${variant}`,['PCM_Sink_CreateEx'],
      'Compares the installed C++ SDK encoder, decoded samples, and peak sidecar at an extended rate or channel count.',async(sdk,mode)=>{
        const nativeName=`sdk-direct-${variant}-peaks.${ext}`;
        const wideCaf=codec==='caf' && channels>128;
        let cafTag,cafPayload;
        const inspect=async name=>{
          if(!wideCaf) return JSON.parse(await reference(`probe-audit-sink-codec-edge ${variant} ${name}`));
          if(name==='direct') {
            cafTag=JSON.parse(await reference(`probe-audit-sink-codec-edge ${variant} direct`));
            if(!Array.isArray(cafTag)) return cafTag;
          }
          const bytes=Uint8Array.from(await reaper.fs.readBinary(name==='direct'?nativeName:name));
          const view=new DataView(bytes.buffer);
          const text=at=>String.fromCharCode(...bytes.subarray(at,at+4));
          same(text(0),'caff','CAF header');
          let sampleRate=0, numChannels=0, data;
          for(let offset=8;offset+12<=bytes.length;) {
            const start=offset+12, size=view.getBigUint64(offset+4);
            check(size<=BigInt(bytes.length-start),'CAF chunk size is inside the file');
            const end=start+Number(size);
            if(text(offset)==='desc') {
              check(size>=32n,'complete CAF audio description');
              sampleRate=view.getFloat64(start);
              numChannels=view.getUint32(start+24);
              same([text(start+8),view.getUint32(start+12),view.getUint32(start+16),view.getUint32(start+20),view.getUint32(start+28)],
                ['lpcm',2,numChannels*3,1,24],'interleaved little-endian 24-bit PCM');
            }
            if(text(offset)==='data' && size>=4n) data=bytes.subarray(start+4,end);
            offset=end;
          }
          check(numChannels===channels && sampleRate>0 && data?.length===64*numChannels*3,'CAF channel count and complete 64-frame PCM payload');
          if(name==='direct') cafPayload=data;
          else check(data.every((byte,i)=>byte===cafPayload[i]),'every CAF PCM byte matches the C++ output');
          const samples=Array.from({length:numChannels*2},(_,i)=>{
            const p=i*3;
            return ((data[p]|data[p+1]<<8|data[p+2]<<16)<<8>>8)/8388608;
          });
          return ['CAF',sampleRate,numChannels,64/sampleRate,samples,cafTag,hashBytes(data)];
        };
        const peek=async name=>Number(await reference('probe-audit-wide-peaks-size '+name));
        const magic=async name=>String.fromCharCode(...Uint8Array.from(await reaper.fs.readBinary(name)).subarray(0,4));
        const direct=await inspect('direct');
        if(!direct) blocked(`C++ SDK could not create or decode ${codec} at ${rate} Hz with ${channels} channels.`);
        if(!Array.isArray(direct)) blocked('C++ writer did not accept the requested channel count: '+JSON.stringify(direct));
        const nativePeaks=await peek(nativeName);
        const signature=await magic(nativeName);
        const expectedRate=codec==='aiff' && rate===1?2:rate;
        if(direct[1]!==expectedRate || direct[2]!==channels || direct[4].length!==channels*(channels>128?2:16) || !nativePeaks)
          blocked('C++ output did not match the request: '+JSON.stringify({decoded:direct.slice(0,4),samples:direct[4].length,nativePeaks}));
        same(signature,{aiff:'FORM',caf:'caff',wv:'wvpk'}[codec],'direct SDK wrote the requested container');
        check(direct[4].some(value=>value>.2) && direct[4].some(value=>value<-.1),'decoded test signal is present');
        if(channels>128) check(direct[4][channels-1]<direct[4][0]-.02,'decoded high-numbered channels preserve distinct samples');
        const filename=`sdk-bridge-${variant}-${mode}.${ext}`;
        let sink;
        try { sink=await sdk('PCM_Sink_CreateEx',0,directory+'/'+filename,direct[5],4,channels,rate,true); }
        catch(error) { throw Error('C++ encoder result '+JSON.stringify({decoded:direct.slice(0,4),nativePeaks})+'. Bridge '+error.code+' '+error.message); }
        check(sink?.handle,'opened the requested encoder');
        let buffer;
        try {
          const frames=channels>128?16:128;
          const block=Array.from({length:channels},(_,channel)=>Array.from({length:frames},(_,i)=>{
            const value=i%2?.25:-.125;
            return channels>128?value-channel/4096:value/(channel+1);
          }));
          let input=block;
          if(channels>128 && mode==='run') {
            const samples=channels*frames;
            const bytes=new Uint8Array(samples*8), view=new DataView(bytes.buffer);
            for(let channel=0;channel<channels;++channel) for(let i=0;i<frames;++i)
              view.setFloat64((channel*frames+i)*8,block[channel][i],true);
            buffer=await native('realloc_cmd_register_buf',null,bytes.length);
            for(let offset=0;offset<bytes.length;offset+=4096)
              await native('method',buffer,'WriteBytes',offset,Array.from(bytes.subarray(offset,offset+4096)));
            input={buffer,samples};
          }
          for(let i=0;i<(channels>128?4:rate===1?1:32);++i) await resourceMethod(mode,sink,'WriteDoubles',input,frames,channels,0,1);
        } finally {
          if(buffer) await reaper.native.release(buffer);
          await reaper.native.release(sink);
        }
        const actual=await inspect(filename);
        same(actual,direct,wideCaf?'same CAF descriptor and PCM payload':'same decoded format, duration and samples');
        same(await magic(filename),signature,'bridge wrote the same container');
        const peakBytes=await peek(filename);
        same(peakBytes,nativePeaks,'same generated peak file length');
        return {codec,type:actual[0],rate:actual[1],requestedRate:rate,channels,frames:wideCaf?64:actual[4].length/channels,
          peakBytes,signature,tag:String.fromCharCode(...direct[5]),verification:wideCaf?'pcm-container':'sdk-decoder'};
      });
  }

  for(const [variant,encoders] of [
    ['extension-limit',[['mp3','l3pm',2]]],
    ['wide-byte-limit',[['aiff','ffia',129],['caf','ffac',129],['wv','kpvw',129]]],
  ]) await probe('windows-audit-sink-codec-'+variant,['PCM_Sink_CreateEx'],
    'Preserves the guards on unsupported encoder rates and signed byte rates.',async(sdk,mode,record)=>{
      for(const [ext,tag,channels] of encoders) {
        const filename=`sdk-codec-limit-${mode}.${ext}`;
        const config=Array.from(new TextEncoder().encode(tag));
        const args=[0,directory+'/'+filename,config,config.length,channels,4000000,true];
        const error=await sdk('PCM_Sink_CreateEx',...args).then(async sink=>{
          if(sink) await reaper.native.release(sink);
          return null;
        },error=>error);
        check(error?.code==='INVALID_ARGUMENT' && error.message.includes('Extended encoder settings'),'encoder guard retained');
        record('PCM_Sink_CreateEx',args,error.code);
        same(await reaper.fs.readBinary(filename).then(()=>true,()=>false),false,'no unsupported output created');
      }
      return {guarded:encoders.length};
    });

  const readAuditWave=async path=>{
    const bytes=Uint8Array.from(await reaper.fs.readBinary(path));
    const view=new DataView(bytes.buffer);
    const tag=at=>String.fromCharCode(...bytes.subarray(at,at+4));
    check(tag(0)==='RIFF' && tag(8)==='WAVE','WAVE file signature');
    const result={};
    for(let at=12;at+8<=bytes.length;) {
      const size=view.getUint32(at+4,true);
      check(at+8+size<=bytes.length,'valid WAVE chunk');
      if(tag(at)==='fmt ') {
        result.channels=view.getUint16(at+10,true);
        result.rate=view.getUint32(at+12,true);
        result.frameBytes=view.getUint16(at+20,true);
      }
      if(tag(at)==='data') {
        result.samples=size/result.frameBytes;
        result.data=bitmapDigest(bytes.subarray(at+8,at+8+size));
        check(bytes.subarray(at+8,at+8+size).some(value=>value!==0),'actual nonzero PCM samples');
      }
      at+=8+size+(size&1);
    }
    return result;
  };

  for(const [variant,rate,channels=1,frames=16384] of [
    ['low',800],['ultra',3072000],['subkilohertz',600],['maximum',4000000],['stereo',3072000,2],['wide',800,160,64],
    ['minwave',1,1,512],['lowstereo',599,2,1024],
    ['wide-minimum',1,512,64],['wide-high',2000000,129,64],['wide-high-edge',1536001,174,64],
  ]) await probe(`windows-audit-sink-${variant}-peaks`,['PCM_Sink_CreateEx'],
    'Compares WAVE samples and generated peak files at an explicit extended sample rate.',async (sdk,mode)=>{
      const direct=`sdk-direct-${variant}-peaks.wav`;
      const output=`sdk-bridge-${variant}-peaks-${mode}.wav`;
      const peek=async path=>Number(await reference('probe-audit-wide-peaks-size '+path));
      same(await reference(`probe-audit-sink-rate-peaks ${variant}`),'written','direct SDK wrote WAVE');
      const expected=await readAuditWave(direct);
      same([expected.rate,expected.channels,expected.samples],[rate,channels,frames],'sample rate, channels and frame count');
      const nativePeaks=await peek(direct);
      check(nativePeaks>0,`native SDK wrote WAVE at ${rate} Hz without a peak sidecar`);
      let sink;
      try { sink=await sdk('PCM_Sink_CreateEx',0,directory+'/'+output,[101,118,97,119],4,channels,rate,true); }
      catch(error) { throw Error(`Native SDK produced ${nativePeaks} peak bytes at ${rate} Hz. Bridge: ${error.code} ${error.message}`); }
      check(sink?.handle,'bridge sink opened');
      try {
        const block=channels>128 ? 16 : 512;
        const planes=Array.from({length:channels},(_,channel)=>Array.from({length:block},(_,i)=>(i%2?.25:-.125)/(channel+1)));
        for(let position=0;position<frames;position+=block)
          await resourceMethod(mode,sink,'WriteDoubles',planes,block,channels,0,1);
      } finally { await reaper.native.release(sink); }
      const actual=await readAuditWave(output);
      same(actual,expected,'same C++ PCM data');
      const peakBytes=await peek(output);
      same(peakBytes,nativePeaks,'same SDK peak sidecar length');
      return {...actual,peakBytes};
    });

  for(const [variant,channels,rate,buildPeaks] of [['low',2,800,false],['wide',129,48000,true]]) await probe(
    `windows-audit-published-sink-profile-${variant}`,['PCM_Sink_CreateEx'],
    'Compares a native encoder profile with C++ PCM output and rejects mismatched dimensions before creating a sink.',async(sdk,mode)=>{
      const ref=action=>reference(`probe-audit-encoder-profile ${variant} ${action}`);
      const peakBytes=async name=>Number(await reference('probe-audit-wide-peaks-size '+name));
      const direct=`sdk-direct-profile-${variant}.wav`;
      same(await ref('direct'),'written','C++ encoder wrote the reference file');
      const expected=await readAuditWave(direct);
      same([expected.channels,expected.rate,expected.samples],[channels,rate,128],'native PCM geometry');
      const expectedPeaks=await peakBytes(direct);
      check(buildPeaks ? expectedPeaks>0 : expectedPeaks===0,'native peak sidecar matches the flag');
      const output=`sdk-profile-${variant}-${mode}.wav`;
      const config={nativeEncoderProfile:`sdk-audit-encoder-profile-${variant}`};
      const rejected=`sdk-profile-rejected-${variant}-${mode}.wav`;
      let sink,buffer;
      try {
        same(await ref('publish'),'1','published an exact encoder profile');
        same(await ref('overflow'),'0','signed byte rate is enforced at publication');
        const before=Number(await ref('calls'));
        for(const [n,sr,peaks] of [[channels+1,rate,buildPeaks],[channels,rate+1,buildPeaks],[channels,rate,!buildPeaks]]) {
          const error=await sdk('PCM_Sink_CreateEx',0,directory+'/'+rejected,config,6,n,sr,peaks).then(()=>null,e=>e);
          check(error?.code==='INVALID_ARGUMENT' && error.message.includes('published profile'),'profile rejects a mismatched combination');
        }
        same(await sdk('PCM_Sink_CreateEx',0,directory+'/'+rejected,config,5,channels,rate,buildPeaks)
          .then(()=>null,error=>error.code),'INVALID_ARGUMENT','configuration byte count must match');
        same(Number(await ref('calls')),before,'factory never sees the rejected combinations');
        same(await reaper.fs.readBinary(rejected).then(()=>true,()=>false),false,'no output for rejected requests');
        sink=await sdk('PCM_Sink_CreateEx',0,directory+'/'+output,config,6,channels,rate,buildPeaks);
        check(sink?.handle,'profile opened the sink');
        same(Number(await ref('calls')),before+1,'SDK used the configured native encoder');
        same(await ref('withdraw'),'1','profile can be withdrawn while the constructed sink remains live');
        same(await sdk('PCM_Sink_CreateEx',0,directory+'/'+rejected,config,6,channels,rate,buildPeaks)
          .then(()=>null,error=>error.code),'INVALID_HANDLE','withdrawn profile cannot start another sink');
        const frames=32;
        const planes=Array.from({length:channels},(_,c)=>Array.from({length:frames},(_,i)=>(i%2?.25:-.125)-c/4096));
        let input=planes;
        if(channels>128) {
          const samples=channels*frames;
          const bytes=new Uint8Array(samples*8),view=new DataView(bytes.buffer);
          for(let c=0;c<channels;++c) for(let i=0;i<frames;++i) view.setFloat64((c*frames+i)*8,planes[c][i],true);
          buffer=await native('realloc_cmd_register_buf',null,bytes.length);
          for(let offset=0;offset<bytes.length;offset+=4096)
            await native('method',buffer,'WriteBytes',offset,Array.from(bytes.subarray(offset,offset+4096)));
          input={buffer,samples};
        }
        for(let block=0;block<4;++block) await resourceMethod(mode,sink,'WriteDoubles',input,frames,channels,0,1);
      } finally {
        if(buffer) await reaper.native.release(buffer);
        if(sink) await reaper.native.release(sink);
        await ref('withdraw');
      }
      const actual=await readAuditWave(output);
      same(actual,expected,'matching nonzero native PCM data');
      same(await peakBytes(output),expectedPeaks,'matching SDK peak sidecar');
      return {...actual,peakBytes:expectedPeaks,profileWithdrawn:true,rejected:5};
    });

  await probe('windows-audit-sink-wide-byte-rate-limit',['PCM_Sink_CreateEx'],
    'Rejects a WAVE byte rate outside the signed SDK range before creating an output.',async (sdk,mode,record)=>{
      const args=[0,directory+'/sdk-byte-limit-'+mode+'.wav',[101,118,97,119],4,175,1536001,true];
      const failure=await sdk('PCM_Sink_CreateEx',...args).then(async sink=>{
        if(sink) await reaper.native.release(sink);
        return null;
      },error=>error);
      check(failure?.code==='INVALID_ARGUMENT' && failure.message.includes('bounded byte rate'),'byte-rate guard retained');
      record('PCM_Sink_CreateEx',args,failure.code);
      same(await reaper.fs.readBinary(`sdk-byte-limit-${mode}.wav`).then(()=>true,()=>false),false,'no output was created');
      return {rate:1536001,channels:175,limited:true};
    });

  for(const [variant,rate] of [['high',1000000],['low',800],['ultra',3072000]]) await probe('windows-audit-sink-'+variant+'-rate',['PCM_Sink_CreateEx'],
    'Compares the WAV sample rate and PCM data with native creation.',async (sdk,mode)=>{
      same(await reference('probe-audit-sink-'+variant+'-rate'),'1','native sink wrote the WAV file');
      const filename='sdk-bridge-'+variant+'-rate-'+mode+'.wav';
      const sink=await sdk('PCM_Sink_CreateEx',0,directory+'/'+filename,[101,118,97,119],4,1,rate,false);
      check(sink?.handle,'bridge sink opened');
      try {
        await resourceMethod(mode,sink,'WriteDoubles',[Array(32).fill(.125)],32,1,0,1);
      } finally { await reaper.native.release(sink); }
      const parse=async file=>{
        const bytes=Uint8Array.from(await reaper.fs.readBinary(file));
        const view=new DataView(bytes.buffer);
        const text=p=>String.fromCharCode(...bytes.subarray(p,p+4));
        check(text(0)==='RIFF'&&text(8)==='WAVE','RIFF WAVE header');
        const result={};
        for(let p=12;p+8<=bytes.length;) {
          const len=view.getUint32(p+4,true), id=text(p);
          check(p+8+len<=bytes.length,'chunk in file bounds');
          if(id==='fmt ') result.rate=view.getUint32(p+12,true);
          if(id==='data') { result.dataLen=len; result.hash=hashBytes(bytes.subarray(p+8,p+8+len)); }
          p+=8+len+(len%2);
        }
        check(result.rate===rate&&result.dataLen>0,'host WAV header and frames');
        return result;
      };
      const actual=await parse(filename);
      same(actual,await parse('sdk-direct-'+variant+'-rate.wav'),'native sample rate and data');
      return actual;
    });

  await probe('windows-audit-sink-lossy-extended-native',['PCM_Sink_CreateEx'],
    'Inspects the installed encoder and decoder after a native extended lossy configuration.',async(_sdk,_mode,record)=>{
      const readings=JSON.parse(await reference('probe-audit-lossy-encoder-limits'));
      check(readings.length===6 && readings.every(row=>row.length===7),'six native encoder results');
      record('PCM_Sink_CreateEx',[],{comparison:'C++ SDK',variants:readings.length});
      return {readings};
    });

  for(const [codec,expectedRate] of [['mp3',8000],['opus',48000]]) await probe(
    'windows-audit-sink-low-lossy-'+codec,['PCM_Sink_CreateEx'],
    'Matches the low-input-rate encoder conversion, decoded PCM and peak sidecar with the C++ SDK.',async(sdk,mode,record)=>{
      const observed=[];
      for(const [variant,rate,channels] of [['low',800,2],['edge',999,1]]) {
        const key=codec+'-'+variant;
        const readback=async name=>JSON.parse(await reference(`probe-audit-lossy-encoder-readback ${key} ${name}`))[0];
        const [,requested,n,writer,decoded,peakBytes,tag]=await readback('direct');
        same([requested,n,writer],[rate,channels,channels],'C++ accepted the input configuration');
        check(decoded?.[0]===codec.toUpperCase() && decoded[1]===expectedRate && decoded[2]===channels &&
          decoded[3]===256 && decoded[4]===1 && tag.length===4 && peakBytes>0,'native output format, samples and peak sidecar');
        const filename=`sdk-lossy-bridge-${key}-${mode}.${codec}`;
        const sink=await sdk('PCM_Sink_CreateEx',0,directory+'/'+filename,tag,tag.length,channels,rate,true);
        check(sink?.handle,'bridge opened the codec at the requested input rate');
        try {
          const frames=256;
          const planes=Array.from({length:channels},()=>Array.from({length:frames},(_,i)=>i%32<16?.25:-.125));
          for(let i=0;i<16;++i) await resourceMethod(mode,sink,'WriteDoubles',planes,frames,channels,0,1);
        } finally { await reaper.native.release(sink); }
        const actual=await readback(filename);
        same(actual[4],decoded,'same native rate, channels and decoded PCM digest');
        same(actual[5],peakBytes,'same native peak sidecar size');
        const args=[0,directory+`/sdk-lossy-rejected-${codec}-${mode}.${codec}`,tag,4,channels,799,true];
        const error=await sdk('PCM_Sink_CreateEx',...args).then(async result=>{
          if(result) await reaper.native.release(result);
          return null;
        },e=>e);
        same(error?.code,'INVALID_ARGUMENT','input rates below the verified range are guarded');
        record('PCM_Sink_CreateEx',args,error.code);
        observed.push({rate,channels,decoded,peakBytes,tag});
      }
      return {codec,observed};
    });

  await probe('windows-audit-sink-empty-extended-native',['PCM_Sink_CreateEx'],
    'Observes the installed default encoder for extended settings with an empty configuration.',async(_sdk,_mode,record)=>{
      const observed={};
      for(const variant of ['low','wide','flac']) {
        const actual=JSON.parse(await reference('probe-audit-sink-empty-extended '+variant));
        observed[variant]=actual;
        record('PCM_Sink_CreateEx',[0,variant,null,0],actual);
      }
      return observed;
    });

  for(const [variant,rate,channels] of [['low',800,1],['wide',48000,129]]) await probe(
    'windows-audit-sink-default-wave-'+variant,['PCM_Sink_CreateEx'],
    'Matches native default WAVE output and generated peaks with an empty configuration.',async(sdk,mode,record)=>{
      const expected=JSON.parse(await reference('probe-audit-sink-empty-extended '+variant));
      same(expected,['WAVE',rate,channels,'wav'],'C++ default encoder and requested dimensions');
      const filename=`sdk-bridge-default-${variant}-${mode}.wav`;
      const args=[0,directory+'/'+filename,null,0,channels,rate,true];
      const sink=await sdk('PCM_Sink_CreateEx',...args);
      check(sink?.handle,'empty WAVE configuration opened the sink');
      const frames=channels>1?16:128;
      let buffer;
      try {
        const block=Array.from({length:channels},(_,channel)=>
          Array.from({length:frames},(_,frame)=>(frame%2?.25:-.125)/(channel+1)));
        let input=block;
        if(channels>1 && mode==='run') {
          const samples=channels*frames;
          const bytes=new Uint8Array(samples*8), view=new DataView(bytes.buffer);
          for(let channel=0;channel<channels;++channel) for(let frame=0;frame<frames;++frame)
            view.setFloat64((channel*frames+frame)*8,block[channel][frame],true);
          buffer=await native('realloc_cmd_register_buf',null,bytes.length);
          for(let offset=0;offset<bytes.length;offset+=4096)
            await native('method',buffer,'WriteBytes',offset,Array.from(bytes.subarray(offset,offset+4096)));
          input={buffer,samples};
        }
        for(let i=0;i<(channels>1?4:32);++i) await resourceMethod(mode,sink,'WriteDoubles',input,frames,channels,0,1);
      } finally {
        if(buffer) await reaper.native.release(buffer);
        await reaper.native.release(sink);
      }
      const nativeFile=`sdk-direct-default-${variant}.wav`;
      const actual=await readAuditWave(filename);
      same(actual,await readAuditWave(nativeFile),'native WAVE header and PCM digest');
      const peakBytes=Number(await reference('probe-audit-wide-peaks-size '+filename));
      const nativePeaks=Number(await reference('probe-audit-wide-peaks-size '+nativeFile));
      check(peakBytes>0,'default encoder generated a peak sidecar');
      same(peakBytes,nativePeaks,'C++ and bridge sidecar size');
      if(variant==='low') {
        const bad=[0,directory+'/sdk-default-with-flac-suffix.flac',null,0,channels,rate,true];
        const error=await sdk('PCM_Sink_CreateEx',...bad).then(async result=>{
          if(result) await reaper.native.release(result);
          return null;
        },e=>e);
        same(error?.code,'INVALID_ARGUMENT','unmatched suffix remains guarded');
        record('PCM_Sink_CreateEx',bad,error.code);
      }
      return {variant,rate,channels,peakBytes,pcm:actual};
    });

  await probe('windows-audit-sink-empty-config',['PCM_Sink_CreateEx'],
    'Compares null configuration with an exact zero length.',async (sdk,mode)=>{
      const observed=[];
      for(const ext of ['wav','flac']) {
        const expected=await reference('probe-audit-sink-empty '+ext);
        const sink=await sdk('PCM_Sink_CreateEx',0,directory+'/sdk-empty-'+mode+'.'+ext,null,0,1,48000,false);
        try {
          same(sink?await native('method',sink,'GetOutputInfoString',128):'none',expected,'native empty-config result for '+ext);
          observed.push({ext,opened:Boolean(sink)});
        } finally {if(sink) await reaper.native.release(sink);}
      }
      return observed;
    });

  await probe('windows-audit-sink-96-channels',['PCM_Sink_CreateEx'],
    'Compares a 96-channel WAV sink with the native SDK header and sample data.',async (sdk,mode)=>{
      same(await reference('probe-audit-sink-wide'),'96','C++ WAVE sink accepts 96 channels');
      const file='sdk-bridge-96-'+mode+'.wav';
      const sink=await sdk('PCM_Sink_CreateEx',0,directory+'/'+file,[101,118,97,119],4,96,48000,false);
      check(sink?.handle,'96-channel WAVE sink');
      try {
        same(await native('method',sink,'GetNumChannels'),96,'SDK channel count');
        const samples=Array.from({length:96},(_,i)=>Array(32).fill((i+1)/256));
        await resourceMethod(mode,sink,'WriteDoubles',samples,32,96,0,1);
      } finally { await reaper.native.release(sink); }
      const parts=async name=>{
        const buf=Uint8Array.from(await reaper.fs.readBinary(name));
        const view=new DataView(buf.buffer);
        const text=offset=>String.fromCharCode(...buf.slice(offset,offset+4));
        check(text(0)==='RIFF'&&text(8)==='WAVE','host produced a WAVE file');
        const result={};
        for(let p=12;p+8<=buf.length;) {
          const size=view.getUint32(p+4,true), kind=text(p);
          check(p+8+size<=buf.length,'complete WAV chunk');
          if(kind==='fmt ') result.channels=view.getUint16(p+10,true);
          if(kind==='data') {result.bytes=size;result.samples=hashBytes(buf.subarray(p+8,p+8+size));}
          p+=8+size+(size%2);
        }
        check(result.channels===96&&result.bytes>0,'encoded samples and channel count');
        return result;
      };
      const actual=await parts(file);
      same(actual,await parts('sdk-direct-96.wav'),'same channel count and sample data as the SDK');
      return actual;
    });

  await probe('windows-audit-published-sink-config',['PCM_Sink_CreateEx'],
    'Compares a multi-byte SDK encoder configuration with direct creation and ownership.',async sdk=>{
      const ref=step=>reference('probe-audit-sink-published '+step);
      const expected=await ref('direct');
      same(expected,'SDK fixture encoder config 73','C++ encoder saw the configuration');
      const config={nativeEncoderConfig:'sdk-audit-encoder'};
      const path=directory+'/sdk-audit-config.rwfixture';
      let sink;
      try {
        same(await ref('publish'),'1','valid encoder descriptor');
        same(await sdk('PCM_Sink_CreateEx',0,path,config,5,1,48000,false)
          .then(()=>null,error=>error.code),'INVALID_ARGUMENT','explicit size must match');
        sink=await sdk('PCM_Sink_CreateEx',0,path,config,6,1,48000,false);
        check(sink?.handle,'real sink created');
        same(await ref('withdraw'),'1','sink has its own configuration copy');
        same(await native('method',sink,'GetOutputInfoString',100),expected,'encoder output after withdrawal');
        return {bytes:6,description:expected};
      } finally {
        if(sink) await reaper.native.release(sink);
        await ref('withdraw');
      }
    });

  await probe('windows-audit-evidence-track-preview-align-large',['PlayTrackPreview2Ex'],
    'Starts a positively aligned track preview and compares actual audio at the next alignment point.',async sdk=>{
      const ref=op=>reference('probe-audit-preview '+op);
      const source=await native('PCM_Source_CreateFromFile',directory+'/sdk-audit-sustained.wav');
      const project=(await native('EnumProjects',-1,null,256)).returnValue;
      const boundary=await native('TimeMap2_QNToTime',project,512);
      const clockTrack=await native('GetTrack',project,0);
      const clock=await audioTake(clockTrack,false,'sdk-audit-sustained.wav',12);
      await native('SetMediaItemInfo_Value',clock.item,'D_POSITION',boundary-4);
      await native('SetMediaItemInfo_Value',clock.item,'D_VOL',.00001);
      await native('UpdateTimeline');
      const position=()=>native('GetPlayPosition2Ex',project);
      const transport=async start=>{
        await native('OnStopButton');
        const length=await native('GetProjectLength',project);
        check(length>boundary,'project extends beyond the alignment point');
        await native('SetEditCurPos',start,false,false);
        await native('OnPlayButton');
        try { await until(()=>native('GetPlayStateEx',project),state=>(state&1)!==0,'REAPER transport is playing'); }
        catch { blocked('REAPER transport did not start: '+JSON.stringify({start,length,audio:await native('Audio_IsRunning')})); }
      };
      const meter=()=>native('Track_GetPeakInfo',target,0);
      let preview;
      try {
        await transport(0);
        const immediate=Number(await ref('track-aligned -1'));
        check(immediate>0,'direct C++ accepted the immediate-play control');
        const controlPeak=await until(meter,peak=>peak>.001,'direct C++ track preview control emits audio',70);
        await ref('stop');
        await until(meter,peak=>peak<.001,'immediate control stops');
        await transport(boundary-2);
        try { await until(position,time=>time>boundary-1.8,'project audio clock is advancing',50); }
        catch { blocked('ASIO immediate preview emitted audio, but the project clock did not advance: '+
          JSON.stringify({controlPeak,boundary,playPosition:await position()})); }
        const status=Number(await ref('track-aligned 128'));
        check(status>0,'native track preview registration at alignment 128');
        const [,nativePeak]=await until(async()=>(await ref('read')).split(' ').map(Number),
          ([position,peak])=>position>0&&peak>.001,'native aligned preview actually emits audio',140)
          .catch(async error=>blocked(error.message+' '+JSON.stringify({controlPeak,status,boundary,
            playPosition:await position()})));
        const nativeTime=await position();
        await ref('stop');
        await until(meter,peak=>peak<.001,'native stop is silent');
        await transport(boundary-2);
        await until(position,time=>time>boundary-1.8,'bridge trial uses the same project audio clock',50);
        let bridge;
        try {bridge=await sdk('PlayTrackPreview2Ex',project,{source,track:target,loop:true,volume:.125},3,128);}
        catch(error) {throw Error(`C++ produced audio at ${nativeTime}s with peak ${nativePeak}. Bridge: ${error.code} ${error.message}`);}
        same(bridge.returnValue,status,'same aligned start status');
        preview=bridge.out.preview;
        check(preview?.handle,'managed track preview');
        const peak=await until(meter,value=>value>.001,'aligned bridge playback emits audio',140);
        const time=await position();
        near(peak,nativePeak,'same preview peak amplitude',.04);
        near(time,nativeTime,'same alignment point',.3);
        return {alignment:128,nativeTime,time,nativePeak,peak};
      } finally {
        await ref('stop');
        if(preview) await reaper.native.release(preview);
        await native('OnStopButton');
        await native('DeleteTrackMediaItem',clockTrack,clock.item);
        if(source) await native('PCM_Source_Destroy',source);
      }
    });

  await probe('windows-audit-track-preview-negative-gain',['PlayTrackPreview2Ex'],
    'Uses additive and cancelling constant PCM signals to check the sign of track preview gain.',async (sdk,mode)=>{
      const ref=op=>reference('probe-audit-preview '+op);
      const source=await native('PCM_Source_CreateFromFile',directory+'/source.wav');
      const control=await audioTake(target,false,'source.wav',120);
      await native('SetMediaItemInfo_Value',control.item,'D_POSITION',0);
      await native('SetMediaItemInfo_Value',control.item,'D_VOL',.125);
      await native('SetMediaItemInfo_Value',control.item,'D_FADEINLEN',0);
      await native('SetMediaItemInfo_Value',control.item,'D_FADEOUTLEN',0);
      await native('SetMediaItemInfo_Value',control.item,'B_LOOPSRC',1);
      await native('SetEditCurPos',0,false,false);
      const meter=()=>native('Track_GetPeakInfo',target,0);
      let preview;
      try {
        await native('OnPlayButton');
        if(!await native('Audio_IsRunning')) blocked('The preview comparison needs an active audio device.');
        const baseline=await until(meter,peak=>peak>.02,'constant PCM track plays');
        const positive=Number(await ref('track-positive'));
        check(positive>0,'C++ accepted positive track gain control');
        const added=await until(meter,peak=>peak>baseline*1.8,'same positive C++ gain adds to PCM');
        near(added,baseline*2,'same-phase direct preview doubles the signal',.005);
        await ref('stop');
        const back=peak=>Math.abs(peak-baseline)<.003;
        await until(meter,back,'positive control stopped');
        const status=Number(await ref('track-negative'));
        if(!(status>0)) blocked('C++ SDK declined the inverted track preview: '+status);
        const cancelled=peak=>peak<baseline*.1;
        const expected=await until(meter,cancelled,'C++ inverse phase cancels the control signal')
          .catch(async error=>blocked(error.message+' C++ status '+status+' baseline '+baseline+' positive control '+added));
        await ref('stop');
        await until(meter,back,'native inverse preview stopped');
        let result;
        try { result=await sdk('PlayTrackPreview2Ex',0,{source,track:target,position:.125,loop:true,volume:-.125},0,-1); }
        catch(error) { throw Error(`C++ inverted preview cancelled PCM at residual ${expected}. Bridge ${error.code} ${error.message}`); }
        preview=result.out.preview;
        same(result.returnValue,status,'same inverted preview registration');
        const actual=await until(meter,cancelled,'bridge inverse phase cancels the control signal');
        const update=volume=>resourceMethod(mode,preview,'Update',{volume});
        same((await update(.125)).volume,.125,'change gain to positive');
        const raised=await until(meter,peak=>peak>baseline*1.8,'updated positive phase adds to PCM');
        near(raised,added,'same positive level as C++',.005);
        same((await update(-.125)).volume,-.125,'change gain back to negative');
        const lowered=await until(meter,cancelled,'updated inverse phase cancels PCM');
        await reaper.native.release(preview);
        preview=null;
        await until(meter,back,'bridge release restores the control signal');
        return {baseline,positiveControl:added,nativeResidual:expected,bridgeResidual:actual,raised,lowered};
      } finally {
        await ref('stop');
        if(preview) await reaper.native.release(preview);
        await native('OnStopButton');
        await native('DeleteTrackMediaItem',target,control.item);
        if(source) await native('PCM_Source_Destroy',source);
      }
    });

  await probe('windows-audit-track-preview-section',['PlayTrackPreview2Ex'],
    'Compares a reverse SECTION from a project take and verifies independent playback.',async sdk=>{
      const ref=op=>reference('probe-audit-preview '+op);
      const meter=()=>native('Track_GetPeakInfo',target,0);
      const audio=await audioTake(target);
      let preview,deleted=false;
      try {
        const chunk=(await native('GetItemStateChunk',audio.item,null,65536,false)).out.strNeedBig;
        const section=chunk.replace(/([ \t]*)(<SOURCE WAVE[\s\S]*?\n[ \t]*>)/,
          '$1<SOURCE SECTION\nLENGTH 0.25\nSTARTPOS 0.125\nMODE 2\nOVERLAP 0.01\n$2\n$1>');
        check(section!==chunk&&await native('SetItemStateChunk',audio.item,section,false),'reverse SECTION');
        const take=await native('GetActiveTake',audio.item);
        const source=await native('GetMediaItemTake_Source',take);
        const status=Number(await ref('track-ex-section'));
        check(status>0,'native SECTION preview');
        const peak=await until(meter,value=>value>.0001,'native preview emits audio');
        await ref('stop');
        await until(meter,value=>value<.0001,'native source stopped');
        const result=await sdk('PlayTrackPreview2Ex',0,{source,track:target,position:.125,loop:true,volume:.01},0,-1);
        preview=result.out.preview;
        same(result.returnValue,status,'same start status');
        check(preview,'managed preview');
        deleted=await native('DeleteTrackMediaItem',target,audio.item);
        check(deleted,'discarding the original take');
        const active=await until(meter,value=>value>.0001,'independent preview continues afterwards');
        return {status,peak,active,independent:deleted};
      } finally {
        if(preview) await reaper.native.release(preview);
        await ref('stop');
        if(!deleted) await native('DeleteTrackMediaItem',target,audio.item);
      }
    });

  for(const [suffix,project,description] of [
    ['immediate',0,'Compares flag combination 3 and a measure-align value well below -1.'],
    ['null-project',null,'Compares audible track previews with an explicit null project.']]) {
    await probe('windows-audit-track-preview-'+suffix,['PlayTrackPreview2Ex'],description,async sdk=>{
        const ref=op=>reference('probe-audit-preview '+op);
        const meter=()=>native('Track_GetPeakInfo',target,0);
        let source,preview;
        try {
          const status=Number(await ref('track-ex-immediate'));
          check(status>0,'native preview started');
          const nativeProgress=await until(async()=>(await ref('read')).split(' ').map(Number),
            ([position,peak])=>position>.125&&peak>.0001,'native track has preview audio');
          await ref('stop');
          await until(meter,value=>value<.0001,'track settles after native preview');
          source=await native('PCM_Source_CreateFromFile',directory+'/source.wav');
          const result=await sdk('PlayTrackPreview2Ex',project,{source,track:target,position:.125,loop:true,volume:.01},3,-4);
          preview=result.out.preview;
          same(result.returnValue,status,'host start result');
          const peak=await until(meter,value=>value>.0001,'track has bridge preview audio');
          return {status,nativeProgress,peak};
        } finally {
          if(preview) await reaper.native.release(preview);
          if(source) await native('PCM_Source_Destroy',source);
          await ref('stop');
        }
      });
  }

  await probe('windows-audit-sdk-stop-track2',['StopTrackPreview2'],
    'Verifies the project-based stop silences a live target track and invalidates the preview token.',async sdk=>{
      const meter=()=>native('Track_GetPeakInfo',target,0);
      const source=await native('PCM_Source_CreateFromFile',directory+'/source.wav');
      let preview;
      try {
        await until(meter,value=>value<.00001,'target initially silent');
        preview=(await native('PlayTrackPreview2',0,{source,track:target,loop:true,volume:.01})).out.preview;
        check(preview,'track preview active');
        const peak=await until(meter,value=>value>.0001,'active preview audio');
        const stopped=await sdk('StopTrackPreview2',0,preview);
        check(stopped,'host returned stop success');
        const stale=await reaper.native.read(preview).then(()=>null,error=>error.code);
        preview=null;
        same(stale,'INVALID_HANDLE','stopped preview handle');
        const quiet=await until(meter,value=>value<peak*.1,'target silent after stopping');
        return {peak,quiet,stopped,stale};
      } finally {
        if(preview) await reaper.native.release(preview);
        if(source) await native('PCM_Source_Destroy',source);
      }
    });

  await probe('windows-audit-sdk-preview-fade-out',['StartPreviewFade'],
    'Observes a real buffered preview fading on its target track in both the SDK and the bridge.',async sdk=>{
      const direct=operation=>reference('probe-audit-preview '+operation);
      const nativePeak=async()=>Number((await direct('read')).split(' ')[1]);
      const peak=()=>native('Track_GetPeakInfo',target,0);
      let control;
      try {
        check(Number(await direct('track-ex'))>0,'native buffered track preview started');
        const before=await until(nativePeak,value=>value>.0001,'native initial preview peak');
        const status=Number(await direct('fade-out'));
        check(status>0,'native buffered preview accepts fade out');
        const after=await until(nativePeak,value=>value<before*.1,'native preview fades to silence');
        control={before,status,after};
      } finally { await direct('stop'); }
      await until(peak,value=>value<.0001,'track quiet after native preview');
      const source=await native('PCM_Source_CreateFromFile',directory+'/source.wav');
      let preview;
      try {
        const started=await native('PlayTrackPreview2Ex',0,{source,track:target,loop:true,volume:.01},1,-1);
        preview=started.out.preview;
        check(preview,'live bridge preview');
        const before=await until(peak,value=>value>.0001,'bridge initial preview peak');
        const status=await sdk('StartPreviewFade',0,preview,.15,2);
        same(status,control.status,'native fade status');
        const after=await until(peak,value=>value<before*.1,'bridge preview fades to silence');
        return {control,before,status,after};
      } finally {
        if(preview) await reaper.native.release(preview);
        await native('PCM_Source_Destroy',source);
      }
    });

  for(const [kind,prefix,owner] of [['takefx','TakeFX_',take],['trackfx','TrackFX_',target]]) {
    const api=prefix+'GetParamSectionName';
    await probe('windows-audit-sdk-'+kind+'-vst3-section',[api],
      'Finds a real VST3 unit in the native SDK and compares the bridge output including its short buffer.',async sdk=>{
        for(const plugin of ['VST3: ValhallaSupermassive','VST3: ReaJSFX','VST3: Pro-Q 3','VST3: Pro-Q 4']) {
          const index=await native(prefix+'AddByName',owner,plugin,...(kind==='trackfx'?[false,-1]:[-1]));
          if(index<0) continue;
          try {
            const [position,length,digest]=(await reference(`probe-audit-sdk-values ${kind} 0 512 GetParamSectionName:${index}:-1:-`))
              .split(' ').map(Number);
            if(!position || !length) continue;
            const param=position-1;
            const rows=[];
            for(const size of [512,6]) {
              const result=await withTextBuffer(size,buffer=>auditValue(kind,0,size,'GetParamSectionName:'+index+':'+param+':-',
                ()=>sdk(api,owner,index,param,buffer,size),'bufOut',false));
              if(size===512) same([result.bytes,hashBytes(bytesFor(result.text))],[length,digest],'actual native VST3 unit');
              rows.push({size,text:result.text});
            }
            return {plugin,param,rows};
          } finally { await native(prefix+'Delete',owner,index); }
        }
        blocked('The tested VST3 plug-ins did not expose a nonempty parameter unit through the stock C++ SDK.');
      });
  }

  await probe('windows-audit-undo-two-documents-cpp',['Undo_CanUndo2'],
    'Uses the unchanged startup checkpoints for the independent SDK Undo control.',async sdk=>{
      const activeHistory=await sdk('Undo_CanUndo2',0);
      const raw=(await reference('probe-audit-undo-documents')).split('\t')[0].trim().split(/\s+/).map(Number);
      same(raw.slice(4),Array(5).fill(1),'C++ independent undo and redo in two tabs');
      return {activeHistory,raw};
    },['call']);

  await probe('windows-audit-undo-two-documents',['Undo_BeginBlock','Undo_BeginBlock2','Undo_EndBlock','Undo_EndBlock2'],
    'Exercises independent Undo across documents and rejects a same-project conflict.',async (sdk,mode,record)=>{
      const background=(await native('EnumProjects',1,null,0)).returnValue;
      check(handle(background),'second project tab exists');
      const edit=async (project,value)=>native('SetMediaTrackInfo_Value',await native('GetTrack',project,0),'D_VOL',value);
      const volume=async project=>native('GetMediaTrackInfo_Value',await native('GetTrack',project,0),'D_VOL');
      const original=await volume(0);
      const prior=original, changed=.4375;
      const write=(name,value)=>reaper.fs.writeText(name,value,{overwrite:true});
      const read=async path=>JSON.parse(await reaper.fs.readText(path).catch(()=> '')||'null');
      const receive=path=>until(async()=>{
        const failure=await read('sdk-undo-error.json');
        if(failure?.error) throw new Error(failure.error);
        return read(path);
      },Boolean,path,180);
      for(const file of ['sdk-undo-ready.json','sdk-undo-done.json','sdk-undo-error.json','sdk-undo-finish.txt']) await write(file,'');
      await write('sdk-undo-mode.txt',mode);
      let active=false, childReady;
      let stage='open foreground Undo';
      try {
        await sdk('Undo_BeginBlock'); active=true;
        check(await edit(0,changed),'foreground change');
        check(await reaper.window.open('undo-child.html',{}),'second document opened');
        stage='open background Undo';
        childReady=await receive('sdk-undo-ready.json');
        same([childReady.busy,childReady.wrongOwner],['UNDO_BUSY','UNDO_BUSY'],'same-project ownership is protected');
        record('Undo_BeginBlock2',[background],childReady.begin);
        same(await volume(0),changed,'foreground holds its own change');
        await sdk('Undo_EndBlock','SDK A document',1); active=false;
        stage='close background Undo';
        await write('sdk-undo-finish.txt','finish');
        const done=await receive('sdk-undo-done.json');
        record('Undo_EndBlock2',[background,'SDK B document',1],done.end);
        same([done.value,await volume(background)],[childReady.edited,childReady.edited],'background retained its own edit');
        stage='undo foreground';
        const undoA=await native('Undo_DoUndo2',0), restoredA=await volume(0);
        stage='undo background';
        const undoB=await native('Undo_DoUndo2',background), restoredB=await volume(background);
        stage='redo both';
        const redoB=await native('Undo_DoRedo2',background), replayedB=await volume(background);
        const redoA=await native('Undo_DoRedo2',0), replayedA=await volume(0);
        same([undoA,restoredA,undoB,restoredB,redoB,replayedB,redoA,replayedA],
          [1,prior,1,childReady.previous,1,childReady.edited,1,changed],'both documents’ recorded volume history');
        return {projects:2,documents:2,conflict:childReady.busy,foregroundUndo:true,backgroundUndo:true};
      } catch(error) {
        throw new Error(`${stage}: ${error.code??''} ${error.message}`);
      } finally {
        if(active) await native('Undo_EndBlock','SDK A cleanup',1).catch(()=>{});
        await write('sdk-undo-finish.txt','finish');
        await edit(0,original).catch(()=>{});
        if(childReady) await edit(background,childReady.original).catch(()=>{});
      }
    });

  await probe('windows-audit-undo-interleaved',['Undo_BeginBlock','Undo_BeginBlock2','Undo_EndBlock','Undo_EndBlock2'],
    'Matches 70 nested Undo levels in each of two interleaved project tabs, including isolated undo and redo.',async sdk=>{
      const current=async()=>handle((await native('EnumProjects',-1,null,0)).returnValue);
      const active=await current();
      const background=(await native('EnumProjects',1,null,0)).returnValue;
      if(!handle(background)||handle(background)===active) blocked('The isolated second project is unavailable.');
      const [numbers, expectedLabelA]=(await reference('probe-audit-undo-interleaved')).split('\t');
      const raw=numbers.trim().split(/\s+/).map(Number);
      same([raw[0],...raw.slice(2)],Array(8).fill(1),'C++ project groups remain independent');
      const volume=async p=>native('GetMediaTrackInfo_Value',await native('GetTrack',p,0),'D_VOL');
      const edit=async (p,value)=>check(await native('SetMediaTrackInfo_Value',await native('GetTrack',p,0),
        'D_VOL',value),'edit fixture track volume');
      const named=async (p,label)=>(await native('Undo_CanUndo2',p))===label;
      const previousA=await volume(0), previousB=await volume(background);
      const valueA=previousA===.375?.5:.375, valueB=previousB===.625?.75:.625;
      await native('Undo_OnStateChangeEx2',0,'SDK A baseline',1,0);
      await native('Undo_OnStateChangeEx2',background,'SDK B baseline',1,0);
      let a=0,b=0;
      try {
        await sdk('Undo_BeginBlock'); ++a;
        await sdk('Undo_BeginBlock2',background); ++b;
        while(a<70) { await sdk('Undo_BeginBlock'); ++a; }
        while(b<70) { await sdk('Undo_BeginBlock2',background); ++b; }
        await edit(0,valueA);
        await edit(background,valueB);
        while(a>1) { await sdk('Undo_EndBlock','SDK A inner',1); --a; }
        const heldA=!(await named(0,'SDK A inner'));
        await sdk('Undo_EndBlock','SDK A outer',1); --a;
        const labelA=await named(0,'SDK A outer');
        const actualLabelA=await native('Undo_CanUndo2',0);
        same(actualLabelA??'',expectedLabelA??'','foreground title matches the direct SDK');
        while(b>1) { await sdk('Undo_EndBlock2',background,'SDK B inner',1); --b; }
        const heldB=!(await named(background,'SDK B inner'));
        await sdk('Undo_EndBlock2',background,'SDK B outer',1); --b;
        const labelB=await named(background,'SDK B outer');
        const undoA=await native('Undo_DoUndo2',0)===1 && await volume(0)===previousA && await volume(background)===valueB;
        const undoB=await native('Undo_DoUndo2',background)===1 && await volume(background)===previousB && await volume(0)===previousA;
        const redoB=await native('Undo_DoRedo2',background)===1 && await volume(background)===valueB && await volume(0)===previousA;
        const redoA=await native('Undo_DoRedo2',0)===1 && await volume(0)===valueA && await volume(background)===valueB;
        const actual=[heldA,labelA,heldB,labelB,undoA,undoB,redoB,redoA,active===await current()].map(Number);
        same(actual,raw,'matching labels, undo, redo and active project');
        return {projects:2,levels:70,actual,foregroundLabel:actualLabelA};
      } finally {
        while(a-->0) await native('Undo_EndBlock','SDK A cleanup',1).catch(()=>{});
        while(b-->0) await native('Undo_EndBlock2',background,'SDK B cleanup',1).catch(()=>{});
        await edit(0,previousA);
        await edit(background,previousB);
      }
    });

  for(const scope of ['foreground','background']) {
    const background=scope==='background';
    const begin='Undo_BeginBlock'+(background?'2':'');
    const end='Undo_EndBlock'+(background?'2':'');
    await probe('windows-audit-native-undo-'+scope,[begin,end],
      'Matches nested native Undo, real track changes, and stable active project against C++.',async sdk=>{
        const current=async()=>handle((await native('EnumProjects',-1,null,0)).returnValue);
        const active=await current();
        const project=background?(await native('EnumProjects',1,null,0)).returnValue:0;
        if(background && (!handle(project)||handle(project)===active)) blocked('The isolated second project is unavailable.');
        const raw=(await reference('probe-audit-undo-depth '+scope)).trim().split(/\s+/).map(Number);
        same(raw.slice(1),[1,1,1,1,1,1],'C++ restores and replays the track edit without switching projects');
        const volume=async()=>native('GetMediaTrackInfo_Value',await native('GetTrack',project,0),'D_VOL');
        const edit=async value=>check(await native('SetMediaTrackInfo_Value',await native('GetTrack',project,0),
          'D_VOL',value),'edit fixture track volume');
        const named=async label=>Number((await native('Undo_CanUndo2',project))===label);
        const args=background?[project]:[];
        const original=await volume();
        const finalVolume=original===.625?.75:.625;
        await native('Undo_OnStateChangeEx2',project,'SDK audit nested baseline',1,0);
        let depth=0;
        try {
          await sdk(begin,...args); ++depth;
          await edit(.375);
          await sdk(begin,...args); ++depth;
          await edit(finalVolume);
          await sdk(end,...args,'SDK audit nested inner',1); --depth;
          const inner=await named('SDK audit nested inner');
          await sdk(end,...args,'SDK audit nested outer',1); --depth;
          const outer=await named('SDK audit nested outer');
          const undone=await native('Undo_DoUndo2',project);
          const restored=Number(Math.abs((await volume())-original)<.00001);
          const redone=await native('Undo_DoRedo2',project);
          const replayed=Number(Math.abs((await volume())-finalVolume)<.00001);
          const actual=[inner,outer,undone,restored,redone,replayed,Number((await current())===active)];
          same(actual,raw,'nested block observations against C++');
          return {scope,raw,actual};
        } finally {
          while(depth-->0) await native(end,...args,'SDK audit nested cleanup',1).catch(()=>{});
          await edit(original);
        }
      });
  }

  await probe('windows-audit-native-ui-refresh-signed-range',['PreventUIRefresh'],
    'Uses the full signed delta range without cancelling another native caller’s refresh hold.',async sdk=>{
      const raw=(await reference('probe-audit-refresh-signed-range')).trim().split(/\s+/).map(Number);
      const read=key=>native('GetMediaTrackInfo_Value',target,key);
      const set=value=>native('SetMediaTrackInfo_Value',target,'I_HEIGHTOVERRIDE',value);
      const layout=()=>native('TrackList_AdjustWindows',false);
      const saved=await read('I_HEIGHTOVERRIDE');
      const before=await read('I_TCPH');
      let held=false,balance=0;
      try {
        same(await reference('probe-audit-refresh-external hold'),'1','another SDK caller owns a refresh hold');
        held=true;
        await sdk('PreventUIRefresh',2147483647); balance=2147483647;
        await sdk('PreventUIRefresh',1); ++balance;
        check(await set(raw[1]),'new requested height');
        await layout();
        const suppressed=await read('I_TCPH');
        await sdk('PreventUIRefresh',-2147483648); balance=0;
        await layout();
        const stillHeld=await read('I_TCPH');
        await reference('probe-audit-refresh-external release'); held=false;
        await layout();
        const after=await read('I_TCPH');
        same([before,raw[1],suppressed,stillHeld,after],raw,'actual suppression and release against SDK');
        return {delta:[2147483647,1,-2147483648],suppressed,stillHeld,after};
      } finally {
        if(balance) await native('PreventUIRefresh',-balance).catch(()=>{});
        if(held) await reference('probe-audit-refresh-external release');
        await set(saved);
        await layout();
      }
    });

  await probe('windows-audit-native-ui-refresh-large',['PreventUIRefresh'],
    'Balances large native refresh deltas and compares the actual track geometry against C++.',async sdk=>{
      const raw=(await reference('probe-audit-refresh-large')).trim().split(/\s+/).map(Number);
      const read=key=>native('GetMediaTrackInfo_Value',target,key);
      const set=value=>native('SetMediaTrackInfo_Value',target,'I_HEIGHTOVERRIDE',value);
      const layout=()=>native('TrackList_AdjustWindows',false);
      const saved=await read('I_HEIGHTOVERRIDE');
      const before=await read('I_TCPH');
      const requested=raw[1];
      let balance=0;
      try {
        await sdk('PreventUIRefresh',4096); balance+=4096;
        await sdk('PreventUIRefresh',17); balance+=17;
        check(await set(requested),'track height override updated');
        await layout();
        const suppressed=await read('I_TCPH');
        await sdk('PreventUIRefresh',-4096); balance-=4096;
        await layout();
        const nested=await read('I_TCPH');
        await sdk('PreventUIRefresh',-17); balance-=17;
        await layout();
        const after=await read('I_TCPH');
        same([before,requested,suppressed,nested,after],raw,'actual track layout against C++');
        same(after,requested,'final layout reflects the edit');
        return {delta:[4096,17,-4096,-17],raw,after};
      } finally {
        if(balance) await native('PreventUIRefresh',-balance);
        await set(saved);
        await layout();
      }
    });

  await probe('windows-audit-sdk-undo-explicit-begin',['Undo_BeginBlock2','Undo_EndBlock'],
    'Opens a project-specific undo block and commits it using the default-project SDK end function.',async (sdk,mode)=>{
      const label='SDK explicit begin '+mode;
      const read=()=>native('GetMediaTrackInfo_Value',track,'D_VOL');
      const before=await read();
      const after=before===.3125?.4375:.3125;
      await native('Undo_OnStateChangeEx2',0,'SDK volume baseline '+mode,1,0);
      let open=false;
      try {
        await sdk('Undo_BeginBlock2',0);
        open=true;
        check(await native('SetMediaTrackInfo_Value',track,'D_VOL',after),'actual track edit');
        await sdk('Undo_EndBlock',label,1);
        open=false;
        same(await native('Undo_CanUndo2',0),label,'named undo block committed');
        same(await native('Undo_DoUndo2',0),1,'native undo success');
        near(await read(),before,'undo restores real track volume');
        same(await native('Undo_DoRedo2',0),1,'native redo success');
        near(await read(),after,'redo restores the new track volume');
        return {label,before,after,undo:true,redo:true};
      } finally {
        if(open) await native('Undo_EndBlock2',0,label,1);
        await native('SetMediaTrackInfo_Value',track,'D_VOL',before);
      }
    });

  await probe('windows-audit-sdk-non-subproject-source',['GetSubProjectFromSource'],
    'Compares a real WAV source against C++ and rejects the same source token after deleting its take.',async sdk=>{
      const audio=await audioTake(target);
      let removed=false;
      try {
        const source=await native('GetMediaItemTake_Source',audio.take);
        const index=(await native('CountMediaItems',0))-1;
        same(await native('GetMediaItem',0,index),audio.item,'fixture WAV occupies the last item index');
        same(await reference('probe-subproject '+index),'null','C++ found no child project for WAV');
        same(await sdk('GetSubProjectFromSource',source),null,'no subproject for WAV');
        removed=await native('DeleteTrackMediaItem',target,audio.item);
        check(removed,'fixture item removed');
        const stale=await sdk('GetSubProjectFromSource',source).then(()=>null,error=>error.code);
        same(stale,'INVALID_HANDLE','removed take invalidates its source');
        return {wav:null,stale};
      } finally { if(!removed) await native('DeleteTrackMediaItem',target,audio.item); }
    });

  await probe('windows-audit-sdk-ui-refresh-depth',['PreventUIRefresh'],
    'Checks whether nested UI suppression defers actual track-height layout until the final release.',async sdk=>{
      const read=()=>native('GetMediaTrackInfo_Value',target,'I_TCPH');
      const original=await native('GetMediaTrackInfo_Value',target,'I_HEIGHTOVERRIDE');
      const layout=()=>native('TrackList_AdjustWindows',false);
      const before=await read();
      const requested=before===160?180:160;
      let outstanding=0;
      try {
        await sdk('PreventUIRefresh',2);
        outstanding=2;
        check(await native('SetMediaTrackInfo_Value',target,'I_HEIGHTOVERRIDE',requested),'changed live track height');
        await layout();
        const suppressed=await read();
        await sdk('PreventUIRefresh',-1);
        --outstanding;
        await layout();
        const partial=await read();
        await sdk('PreventUIRefresh',-1);
        --outstanding;
        await layout();
        const after=await read();
        check(after!==before && after>=requested-2,'host applied track height');
        if(suppressed!==before || partial!==before)
          blocked('TrackList_AdjustWindows calculates geometry while UI refresh is suppressed: '+JSON.stringify({before,suppressed,partial,after}));
        const underflow=await sdk('PreventUIRefresh',-1).then(()=>null,error=>error.code);
        same(underflow,'INVALID_ARGUMENT','cannot release another document or host count');
        return {before,suppressed,partial,after,underflow};
      } finally {
        if(outstanding) await native('PreventUIRefresh',-outstanding);
        await native('SetMediaTrackInfo_Value',target,'I_HEIGHTOVERRIDE',original);
        await layout();
      }
    });

  await probe('windows-audit-sdk-duplicate-menu-tree',['DuplicateCustomizableMenu'],
    'Compares native nested cloning and inspects both managed copies after the original child is destroyed.',async sdk=>{
      const run=operation=>reference('probe-audit-menu-duplicate '+operation);
      const command=Number(await run('id'));
      check(command>0,'native nested action ID');
      let first,second;
      try {
        same(await run('attach'),'nested copy','C++ creates a distinct nested menu');
        const source=await native('GetContextMenu',0);
        const other=await native('GetContextMenu',1);
        first=(await sdk('DuplicateCustomizableMenu',source,null)).out.destmenu;
        second=(await sdk('DuplicateCustomizableMenu',other,null)).out.destmenu;
        check(first && second,'actual owned destinations');
        const replacement=await sdk('DuplicateCustomizableMenu',source,second);
        same([replacement.returnValue,replacement.out.destmenu],[true,second],'existing destination reused');
        same(await run('detach'),'detached','original submenu removed');
        const find=(items,depth)=>items.some(item=>item.children ? find(item.children,depth+1) : depth>0 && item.command===command);
        const trees=[await reaper.native.read(first),await reaper.native.read(second)];
        check(trees.every(tree=>find(tree,0)),'both copies retain the original nested command');
        same(trees[0],trees[1],'fresh and reused copies contain identical native structure');
        await reaper.native.release(first);
        same(await reaper.native.read(first).then(()=>null,e=>e.code),'INVALID_HANDLE','released menu is unreadable');
        first=null;
        return {nested:true,reused:true,stale:'INVALID_HANDLE',topLevel:trees[0].length};
      } finally {
        await run('detach').catch(()=>{});
        if(first) await reaper.native.release(first).catch(()=>{});
        if(second) await reaper.native.release(second).catch(()=>{});
      }
    });

  for(const [api,kind] of [['EnumTrackMIDIProgramNames','midiprogram'],['EnumTrackMIDIProgramNamesEx','midiprogramex']])
    await probe('windows-audit-sdk-'+kind,[api],
      'Reads available MIDI programs from a real VST instrument and compares the SDK text buffer.',async sdk=>{
        for(const plugin of ['VSTi: SDK MIDI Programs','VSTi: ReaSynth','VST: ReaControlMIDI']) {
          const index=await native('TrackFX_AddByName',target,plugin,false,-1);
          if(index<0) continue;
          try {
            const [status]=(await reference('probe-audit-sdk-values '+kind+' 0 256 0')).split(' ').map(Number);
            if(!status) continue;
            const args=kind==='midiprogram'?[1]:[0,target];
            const read=(program,size)=>withTextBuffer(size,buffer=>auditValue(kind,0,size,String(program),
              ()=>sdk(api,...args,program,buffer,size),'programName',true));
            const first=await read(0,256);
            const second=await read(1,256);
            const short=await read(0,6);
            check(first.text && short.text===first.text.slice(0,5),'real program and bounded output');
            return {plugin,first:first.text,second:second.text,short:short.text};
          } finally { await native('TrackFX_Delete',target,index); }
        }
        blocked('The available plug-ins did not populate a MIDI program name through the native SDK.');
      });

  for(const [api,kind] of [['EnumTrackMIDIProgramNames','midiprogram'],['EnumTrackMIDIProgramNamesEx','midiprogramex']])
    await probe('windows-audit-evidence-'+kind+'-end',[api],
      'Checks the end of an actual instrument program list against the native SDK.',async sdk=>{
        const index=await native('TrackFX_AddByName',target,'VSTi: SDK MIDI Programs',false,-1);
        if(index<0) blocked('The MIDI program fixture was not found in the private VST path.');
        try {
          const [first]=(await reference('probe-audit-sdk-values '+kind+' 0 256 0')).split(' ').map(Number);
          check(first===1,'the instrument exposes MIDI programs');
          const args=kind==='midiprogram'?[1]:[0,target];
          const result=await withTextBuffer(256,buffer=>auditValue(kind,0,256,'128',
            ()=>sdk(api,...args,128,buffer,256),'programName',true));
          check(result.status===0,'exhausted program list');
          return result;
        } finally { await native('TrackFX_Delete',target,index); }
      });

  await probe('windows-audit-sdk-accessor-hash-parity',['GetAudioAccessorHash'],
    'Compares fixed hash outputs for two live decoded audio accessors and validates their closed tokens.',async sdk=>{
      const audio=await audioTake(target,false,'source.wav',1);
      const rows=[];
      try {
        for(const [api,owner,start,probe] of [['CreateTakeAudioAccessor',audio.take,.125,'probe-accessor-hash'],
          ['CreateTrackAudioAccessor',target,1.125,'probe-track-hash']]) {
          const [nativeRead,bytes]=(await reference(probe)).split(' ').map(Number);
          const accessor=await native(api,owner);
          check(accessor && nativeRead===1,'stock SDK decoded source');
          let hash;
          try {
            const decoded=await native('GetAudioAccessorSamples',accessor,48000,1,start,16,null);
            check(decoded.returnValue===1 && Object.values(decoded.out).some(values=>Array.isArray(values) && values.some(v=>v!==0)),
              'bridge audio accessor has real decoded samples');
            hash=(await sdk('GetAudioAccessorHash',accessor,null)).out.hashNeed128;
            same(bytesFor(hash).length,bytes,'both paths return the same native hash extent');
          } finally { await native('DestroyAudioAccessor',accessor); }
          const closed=await sdk('GetAudioAccessorHash',accessor,null).then(()=>null,e=>e.code);
          same(closed,'INVALID_HANDLE','destroyed accessor is rejected');
          rows.push({kind:api,bytes,closed});
        }
        return rows;
      } finally { await native('DeleteTrackMediaItem',target,audio.item); }
    });

  const sourceInfo=async source=>[
    (await native('GetMediaSourceType',source,null,128)).out.typebufOut,
    await native('GetMediaSourceNumChannels',source),await native('GetMediaSourceSampleRate',source),
    (await native('GetMediaSourceLength',source,null)).returnValue];
  const compareSource=async(source,where)=>{
    const [type,...numbers]=(await reference('probe-audit-source-body '+where)).split(' ');
    const metadata=await sourceInfo(source);
    same(metadata,[type,...numbers.map(Number)],'native PCM source type, rate, channels and length');
    check(metadata[0]==='WAVE' && metadata[2]>0 && metadata[3]>0,'live decoded WAV');
    return metadata;
  };

  await probe('windows-audit-sdk-create-source-ownership',['PCM_Source_CreateFromFile'],
    'Checks actual decoder identity, independent duplicate ownership and missing-file parity.',async sdk=>{
      const file=directory.replace(/\\/g,'/')+'/source.wav';
      const first=await sdk('PCM_Source_CreateFromFile',file);
      let second,closed=false;
      try {
        const metadata=await compareSource(first,'file');
        second=await sdk('PCM_Source_CreateFromFile',file);
        check(handle(first) && handle(second) && handle(first)!==handle(second),'independent owned decoders');
        await native('PCM_Source_Destroy',first);
        closed=true;
        same(await sourceInfo(second),metadata,'second decoder survives release of first');
        const direct=await reference('probe-audit-source-body missing');
        const missing=await sdk('PCM_Source_CreateFromFile',directory+'/sdk-nonexistent-source.wav');
        try {
          same(Boolean(missing),direct!=='null','matches C++ missing-file behavior');
          if(missing) same(await sourceInfo(missing),(await reference('probe-audit-source-body missing')).split(' ').map((x,i)=>i?Number(x):x),'same offline source');
        } finally { if(missing) await native('PCM_Source_Destroy',missing); }
        return {metadata,independent:true,missing:!missing};
      } finally {
        if(first && !closed) await native('PCM_Source_Destroy',first);
        if(second) await native('PCM_Source_Destroy',second);
      }
    });

  await probe('windows-audit-sdk-borrowed-take-source',['GetMediaItemTake_Source'],
    'Uses the actual source attached to a real take and tests lifetime after its owner is removed.',async sdk=>{
      const audio=await audioTake(target);
      let removed=false;
      try {
        const source=await sdk('GetMediaItemTake_Source',audio.take);
        const metadata=await compareSource(source,'take');
        same(await sdk('GetMediaItemTake_Source',audio.take),source,'same live borrowed source');
        removed=await native('DeleteTrackMediaItem',target,audio.item);
        check(removed,'removed the source owner');
        const stale=await sourceInfo(source).then(()=>null,e=>e.code);
        same(stale,'INVALID_HANDLE','removed owner invalidates source token');
        return {metadata,stale};
      } finally { if(!removed) await native('DeleteTrackMediaItem',target,audio.item); }
    });

  await probe('windows-audit-sdk-take-property-spectral',['GetSetMediaItemTakeInfo'],
    'Reads and writes actual SDK spectral properties, including one read-triggered point insertion.',async sdk=>{
      const audio=await audioTake(target);
      const property=(key,value=null)=>sdk('GetSetMediaItemTakeInfo',audio.take,key,value);
      try {
        const source=await property('P_SOURCE');
        same(source,await native('GetMediaItemTake_Source',audio.take),'SDK take source identity');
        const fresh=await native('PCM_Source_CreateFromFile',directory+'/source.wav');
        check(fresh && await property('P_SOURCE',fresh),'replace take source using the legacy property');
        same(await property('IP_SPECEDIT:CNT'),0,'no edits initially');
        same(await property('IP_SPECEDIT:ADD'),0,'read-triggered add returns new index');
        same(await property('D_SPECEDIT:0:POSITION',.125),.125,'position returns the new SDK value');
        same(await property('D_SPECEDIT:0:LENGTH',.25),.25,'length returns the new SDK value');
        same(await property('F_SPECEDIT:0:GAIN',.5),.5,'gain returns the new SDK value');
        same(await property('B_SPECEDIT:0:SELECTED',true),true,'SDK bool input and return');
        await property('IP_SPECEDIT:SORT');
        const initial=await property('I_SPECEDIT:0:TOPFREQ_CNT');
        await property('I_SPECEDIT:0:TOPFREQ_ADD:0.125:1000',0);
        const state=(await reference('probe-audit-take-spectrum state')).trim().split(' ').map(Number);
        same(state,[1,.125,.25,.5,1,initial+1],'C++ sees the requested actual spectral edits and one new point');
        await property('IP_SPECEDIT:DELETE:0');
        same(await property('IP_SPECEDIT:CNT'),0,'read-triggered deletion');
        return {state,deleted:true,sourceReplaced:true};
      } finally { await native('DeleteTrackMediaItem',target,audio.item); }
    });

  await probe('windows-audit-sdk-hires-stereo',['HiresPeaksFromSource'],
    'Compares the actual high-resolution max and min for each channel of a deterministic stereo WAV.',async sdk=>{
      const frames=480;
      const wave=new ArrayBuffer(44+4*frames);
      const bytes=new Uint8Array(wave);
      const data=new DataView(wave);
      for(const [offset,text] of [[0,'RIFF'],[8,'WAVEfmt '],[36,'data']]) bytes.set(bytesFor(text),offset);
      for(const [offset,value] of [[4,wave.byteLength-8],[16,16],[24,48000],[28,192000],[40,4*frames]])
        data.setUint32(offset,value,true);
      for(const [offset,value] of [[20,1],[22,2],[32,4],[34,16]]) data.setUint16(offset,value,true);
      for(let frame=0;frame<frames;++frame) {
        data.setInt16(44+frame*4,frame%2===0?8192:-4096,true);
        data.setInt16(46+frame*4,frame%2===0?4096:-16384,true);
      }
      const file='sdk-hires-stereo.wav';
      await reaper.fs.writeBinary(file,bytes,{overwrite:true});
      const source=await native('PCM_Source_CreateFromFile',directory+'/'+file);
      check(source,'stereo fixture opened');
      try {
        const [points,mode,minima,...samples]=(await reference('probe-audit-hires stereo')).split(' ').map(Number);
        check(points>0 && points<=8 && minima===1,'C++ delivered actual two-channel extrema');
        const result=(await sdk('HiresPeaksFromSource',source,{channels:2,rate:1000,sampleRate:48000,
          start:.005,points:8,includeMin:true})).out.block;
        same([result.points,result.mode],[points,mode],'C++ and bridge point extent');
        same(result.max,samples.slice(0,points*2),'interleaved maxima');
        same(result.min,samples.slice(16,16+points*2),'interleaved minima');
        check(result.max.includes(.25) && result.min.includes(-.5),'known per-channel signal measured');
        return {points,mode,left:[result.max[0],result.min[0]],right:[result.max[1],result.min[1]]};
      } finally { await native('PCM_Source_Destroy',source); }
    });

  await probe('windows-audit-evidence-hires-extra-slots',['HiresPeaksFromSource'],
    'Compares both output slots for spectral, spectrogram and loudness data in the same high-resolution PCM source.',async (sdk,mode)=>{
      const media=await audioTake(target,false,'spectral.wav',2);
      const rows=[];
      try {
        const source=await native('GetMediaItemTake_Source',media.take);
        for(const [type,stride,rate] of [['s',4,40],['g',192,40],['G',1536,256],['r',8,20]]) {
          for(const slot of [0,1]) {
            const [points,kind,expected,digest,maxima]=JSON.parse(await reference('probe-audit-hires-extra '+type+' '+rate+' '+slot));
            const buffer=await native('realloc_cmd_register_buf',[],stride*8);
            try {
              const extras=slot===0?[{type,buffer}]:[null,{type,buffer}];
              const result=(await sdk('HiresPeaksFromSource',source,{channels:1,points:8,rate,sampleRate:48000,start:.125,extras})).out.block;
              const data=result.extras[slot];
              check(points>0,'real decoder returns waveform samples');
              same([result.points,result.mode,data.points,data.bytes],[points,kind,expected,stride*expected],'C++ block layout '+type);
              for(let i=0;i<points;i++) near(result.max[i],maxima[i],'SDK waveform sample');
              if(expected) {
                const storage=[];
                for(let offset=0;offset<data.bytes;offset+=1024)
                  storage.push(...await native('method',buffer,'ReadBytes',offset,Math.min(1024,data.bytes-offset)));
                same(hashBytes(storage),digest,'actual native extra bytes '+type);
              }
              rows.push({type,slot,points,dataPoints:data.points});
            } finally { await reaper.native.release(buffer); }
          }
        }
        return rows;
      } finally { await native('DeleteTrackMediaItem',target,media.item); }
    });

  await probe('windows-audit-evidence-audio-no-minimum',['GetPeaksBitmap'],
    'Compares audio pixel output with no minima, with minima and with both SDK sample-rate hints.',async (sdk,mode,record)=>{
      const reported=JSON.parse(await reference('probe-audit-audio-no-min block'));
      check(reported.some(([, ,minimum,result,changed])=>minimum && result===1 && changed>0),'C++ bitmap drawing positive control');
      const bitmap=await native('LICE_CreateBitmap',0,16,40);
      const max=Array.from({length:16},(_,i)=>(i%7+1)/8);
      const rows=[];
      try {
        for(const [drawMode,sampleRate,minimum,returned,changed,expected] of reported) {
          const block={mode:drawMode,channels:1,points:16,rate:40,sampleRate,max};
          if(minimum) block.min=max.map(value=>-value);
          const background=0x32124365;
          await native('LICE_Clear',bitmap,background);
          const result=await sdk('GetPeaksBitmap',block,1,16,40,bitmap).then(value=>({value}),error=>({error:error.code}));
          if(result.error) record('GetPeaksBitmap',[block,1,16,40,bitmap],result);
          const pixels=await resourceMethod(mode,bitmap,'ReadPixels',0,0,16,40);
          const actual=pixels.filter(value=>value!==background).length;
          if(!result.error) {
            same(+Boolean(result.value),+Boolean(returned),'same bitmap return');
            same([actual,bitmapDigest(pixels)],[changed,expected],'same actual pixels');
          } else if(minimum) throw Error('Bridge rejected the drawing positive control '+result.error);
          rows.push({drawMode,sampleRate,minimum,nativeReturned:returned,nativePixels:changed,bridgePixels:actual,bridgeError:result.error});
        }
        return rows;
      } finally { await reaper.native.release(bitmap); }
    });

  await probe('windows-audit-evidence-peak-null-destination',['GetPeaksBitmap'],
    'Checks the raw null destination and compares managed allocation with a C++ caller-owned bitmap.',async (sdk,mode)=>{
      const [nativeReturnsBitmap,gdiType,typedImage,nativeHash]=JSON.parse(await reference('probe-audit-peak-null-bitmap audio'));
      const inPlace=JSON.parse(await reference('probe-audit-audio-no-min control')).find(row=>row[0]===0 && row[1]===48000 && row[2]);
      check(inPlace?.[3]===1,'C++ caller-owned bitmap returns the same object');
      const max=Array.from({length:16},(_,i)=>(i%7+1)/8);
      const block={mode:0,channels:1,points:16,rate:40,sampleRate:48000,max,min:max.map(v=>-v)};
      const bitmap=await sdk('GetPeaksBitmap',block,1,16,40,null);
      check(bitmap?.handle,'bridge allocates a document-owned bitmap');
      try {
        const pixels=await resourceMethod(mode,bitmap,'ReadPixels',0,0,16,40);
        check(pixels.some(Boolean),'actual managed image drawn');
        const hash=bitmapDigest(pixels);
        same(hash,inPlace[5],'matches the C++ caller-owned drawing');
        if(typedImage) same(hash,nativeHash,'matches the C++ default bitmap pixels');
        return {nativeReturnsBitmap:Boolean(nativeReturnsBitmap),gdiType,typedImage:Boolean(typedImage),managedPixels:pixels.length};
      } finally { await reaper.native.release(bitmap); }
    });

  await probe('windows-audit-sdk-midi-refresh-active',['MIDI_RefreshEditors'],
    'Compares refresh with a live stock MIDI editor and preserves the active take and MIDI data.',async sdk=>{
      await native('SetMediaItemSelected',item,true);
      await native('Main_OnCommand',40153,0);
      const editor=await until(()=>native('MIDIEditor_GetActive'),Boolean,'actual MIDI editor opened');
      try {
        same(await native('MIDIEditor_GetTake',editor),take,'active MIDI editor take');
        const hash=async()=>(await native('MIDI_GetHash',take,false,null,128)).out.hashOut;
        const before=await hash();
        check(typeof before==='string' && before.length>0,'actual MIDI data hash');
        same(await reference('reference midi'),'called','direct C++ refreshed the stock editor');
        same(await hash(),before,'native refresh leaves MIDI events intact');
        await sdk('MIDI_RefreshEditors',take);
        const active=await native('MIDIEditor_GetActive');
        check(active,'refreshed editor remains open');
        same(await native('MIDIEditor_GetTake',active),take,'refreshed editor remains attached');
        same(await hash(),before,'bridge refresh leaves MIDI events intact');
        return {live:true,eventsPreserved:true,cpp:true};
      } finally {
        const active=await native('MIDIEditor_GetActive');
        if(active) await native('MIDIEditor_OnCommand',active,2);
      }
    });

  await probe('windows-audit-sdk-custom-context-use',['AddCustomizableMenu'],
    'Checks that the native host consumes an untitled, non-main-menu registration.',async (sdk,mode)=>{
      const [registered,duplicate,callbacks,digest]=JSON.parse(await reference('probe-audit-custom-popup '+mode));
      same(registered,1,'C++ registered the untitled context menu');
      same(duplicate,0,'C++ rejects the same persistent ID');
      const id='audit-context-'+mode;
      same(await sdk('AddCustomizableMenu',id,null,null,false),true,'bridge registered the untitled context menu');
      same(await sdk('AddCustomizableMenu',id,null,null,false),false,'same entry ID cannot be registered twice');
      if(digest) {
        for(const namespace of menuPrefixes) {
          const result=await native('Menu_GetHash',namespace+'_'+id,1,null,128);
          if(result.returnValue && Object.values(result.out).includes(digest))
            return {registered:true,duplicateRejected:true,customizedHash:digest,callbacks};
        }
      }
      if(!callbacks) blocked('C++ parity for untitled registration and duplicate rejection. No matching native menu hash or popup callback.');
      const menuCount=()=>reference('probe-audit-custom-popup count').then(Number);
      const start=await menuCount();
      const parent=await native('GetMainHwnd');
      for (const namespace of menuPrefixes) {
        await native('ShowPopupMenu',namespace+'_'+id,100,120,parent,null,0,0);
        if(await menuCount()>start) return {registered:true,callbacks,duplicateRejected:true};
      }
      throw Error('The host did not open a registered entry-local context menu');
    });

  await probe('windows-audit-sdk-menu-shortcut-reprocess',['kbd_reprocessMenu'],
    'Rewrites the stale accelerator label of a real stock command in a nested REAPER menu.',async sdk=>{
      const state=step=>reference('probe-audit-menu-shortcut '+step);
      const section=await native('SectionFromUniqueID',0);
      const desc=await native('GetActionShortcutDesc',section,40001,0,null,256);
      check(desc.returnValue,'stock action has a keyboard shortcut');
      try {
        const stale=await state('prepare');
        same(stale,'SDK insert track\tOld binding','stale shortcut text installed');
        const control=await state('direct');
        if(control===stale) blocked('C++ left the nested stock command shortcut text unchanged.');
        same(await state('prepare'),stale,'reset before bridge call');
        const menu=await native('GetContextMenu',0);
        await sdk('kbd_reprocessMenu',menu,section);
        const updated=await state('inspect');
        same(updated,control,'same exact nested shortcut label as C++');
        check(updated.includes('\t') && !updated.includes('Old binding'),'host replaced the accelerator caption');
        return {stale,updated,control,shortcut:Object.values(desc.out).find(v=>typeof v==='string')};
      } finally { await state('clean'); }
    });

  await probe('windows-audit-sdk-active-save',['GetCurrentProjectInLoadSave'],
    'Keeps a real project-config save callback active while the isolated document reads that project.',async (sdk,mode)=>{
      const label='sdk-audit-save-'+mode;
      same(await reference('probe-audit-save-gate '+mode),'scheduled','native save scheduled');
      let project,tracks;
      try {
        const state=await until(()=>reaper.fs.readText(label+'-ready.txt').catch(()=>''),Boolean,'active save callback');
        same(state,'active','C++ received a live saving project');
        project=await sdk('GetCurrentProjectInLoadSave');
        check(handle(project),'bridge returned the live saving project');
        tracks=await native('CountTracks',project);
        same(tracks,await native('CountTracks',0),'saving project can be read');
      } finally {
        await reaper.fs.writeText(label+'-done.txt','done',{overwrite:true});
        await until(()=>reaper.fs.readText(label+'-saved.txt').catch(()=>''),Boolean,'native save completed');
      }
      const closed=await reaper.fs.readText(label+'-closed.txt');
      same(closed,'1','host left the callback after the bridge call');
      same(await sdk('GetCurrentProjectInLoadSave'),null,'later calls see no save context');
      check((await reaper.fs.readText(label+'.rpp')).startsWith('<REAPER_PROJECT'),'real temporary RPP written');
      return {tracks,inside:true,outside:null};
    });

  await probe('windows-audit-evidence-active-load',['GetCurrentProjectInLoadSave'],
    'Compares the live project during a real project-config load callback with the C++ SDK.',async (sdk,mode,record)=>{
      const label='sdk-audit-load-'+mode;
      const read=path=>reaper.fs.readText(path).catch(()=>'');
      await native('Main_SaveProjectEx',0,directory+'/'+label+'-control.rpp',8);
      const saved=await read(label+'-control.rpp');
      check(saved.startsWith('<REAPER_PROJECT') && saved.includes('REAWEB_SDK_SAVE_TRACE 1'),'real project extension chunk');
      await reaper.fs.writeText(label+'.rpp',saved.replace('REAWEB_SDK_SAVE_TRACE 1','REAWEB_SDK_AUDIT_LOAD 1'),{overwrite:true});
      same(await reference('probe-audit-load-gate '+mode),'scheduled','native project open scheduled');
      let outcome;
      try {
        const signal=await until(async()=>await read(label+'-ready.txt') || await read(label+'-finished.txt'),
          Boolean,'project load callback');
        if(signal==='finished') blocked('The isolated RPP load did not enter the project-config probe.');
        same(signal,'active','native SDK returned the project during load');
        if(await read(label+'-finished.txt')) blocked('The project load finished before this document could invoke the bridge.');
        outcome=await sdk('GetCurrentProjectInLoadSave').then(value=>({value}),error=>({error:error.code}));
      } finally { await reaper.fs.writeText(label+'-done.txt','done',{overwrite:true}); }
      await until(()=>read(label+'-finished.txt'),Boolean,'project load completed');
      if(outcome.error==='PROJECT_CHANGED') {
        const comparison={nativeActive:true,bridgeError:outcome.error};
        record('GetCurrentProjectInLoadSave',[],comparison);
        return comparison;
      }
      check(handle(outcome.value),'live project handle during SDK load');
      same(await read(label+'-closed.txt'),'1','load callback closed cleanly');
      same(await sdk('GetCurrentProjectInLoadSave'),null,'no active load after project open');
      return {inside:true,outside:null};
    });

  for (const [kind,api] of [['render','SetRenderLastError'],['script','ReaScriptError']]) {
    const test='windows-audit-sdk-'+kind+'-context';
    await probe(test,[api],'Compares the actual host diagnostic with the same active SDK context.',async (sdk,mode)=>{
      const command=phase=>reference('probe-audit-diagnostic '+kind+'-'+phase+'-'+mode);
      const base=phase=>'sdk-audit-'+kind+'-'+phase+'-'+mode;
      const read=path=>reaper.fs.readText(path).catch(()=>'');
      const message=phase=>'SDK audit '+phase+' '+kind+' diagnostic';
      const diagnostics=async()=>{
        const snapshot=await read('sdk-ui.json').then(value=>value ? JSON.parse(value) : {});
        return snapshot.events?.[test+' '+mode+':diagnostics']??[];
      };
      const find=async phase=>(await diagnostics()).some(text=>text.includes(message(phase)));
      same(await command('direct'),'scheduled','native diagnostic fixture scheduled');
      let control=false;
      for (let i=0;i<25 && !control;++i) {
        control=await find('native');
        if(!control) await new Promise(resolve=>setTimeout(resolve,80));
      }
      if(!control) {
        const details={messages:await diagnostics()};
        for(const field of kind==='render'?['format','sink']:['action','entered','hook'])
          details[field]=await read(base('direct')+'-'+field+'.txt');
        blocked('Native SDK did not expose the expected '+kind+' diagnostic: '+JSON.stringify(details));
      }
      await until(()=>read(base('direct')+'-finished.txt'),Boolean,'native diagnostic completed');
      same(await command('bridge'),'scheduled','bridge diagnostic fixture scheduled');
      const gate=base('bridge');
      const state=await until(()=>read(gate+'-ready.txt'),Boolean,'active diagnostic context');
      if(state!=='active') blocked('The host runs this callback outside the main thread: '+state);
      try {
        await sdk(api,message('bridge'));
      } finally {
        await reaper.fs.writeText(gate+'-done.txt','done',{overwrite:true});
      }
      await until(()=>find('bridge'),Boolean,'displayed bridge diagnostic');
      await until(()=>read(gate+'-finished.txt'),Boolean,'bridge diagnostic completed');
      same(await read(gate+'-closed.txt'),'1','SDK call completed inside the active context');
      return {native:message('native'),bridge:message('bridge'),active:true};
    });
  }

  await probe('windows-audit-evidence-render-sink-context',['SetRenderLastError'],
    'Invokes the real failing encoder factory and compares the native and bridged setter in its callback.',async (sdk,mode)=>{
      const file=(phase,suffix)=>'sdk-audit-render-sink-'+phase+'-'+mode+'-'+suffix+'.txt';
      const read=(phase,suffix)=>reaper.fs.readText(file(phase,suffix)).catch(()=> '');
      const start=phase=>reference('probe-audit-sink-diagnostic '+phase+'-'+mode);
      same(await start('direct'),'scheduled','direct fixture triggered');
      same(await until(()=>read('direct','factory'),Boolean,'actual native factory returned'),'failed','intentionally failed sink');
      same(await read('direct','sink'),'creating','native entered encoder creation');
      same(await read('direct','setter'),'called','C++ invoked the SDK setter in the callback');
      same(await start('bridge'),'scheduled','bridge fixture triggered');
      const ready=await until(()=>read('bridge','ready'),Boolean,'failing encoder is active');
      if(ready!=='active') blocked('The failed factory ran outside the host main thread. '+ready);
      try {
        await sdk('SetRenderLastError','SDK audit bridge render diagnostic');
      } finally { await reaper.fs.writeText(file('bridge','done'),'done',{overwrite:true}); }
      same(await until(()=>read('bridge','factory'),Boolean,'bridge fixture finished'),'failed','same failed creation');
      same(await read('bridge','closed'),'1','bridge completed within the encoder callback');
      return {nativeFactory:'failed after setter',bridgeFactory:'failed after setter'};
    });

  await probe('windows-audit-evidence-render-section-diagnostic',['SetRenderLastError'],
    'Checks whether the real RenderFileSection operation reaches a registered failing encoder.',async (sdk,mode,record)=>{
      const base='sdk-audit-render-section-direct-'+mode;
      const read=name=>reaper.fs.readText(base+'-'+name+'.txt').catch(()=> '');
      same(await reference('probe-audit-render-section-'+mode),'scheduled','native file section renderer scheduled');
      const outcome=await until(()=>read('section'),Boolean,'real file render returned');
      const sink=await read('sink'), setter=await read('setter');
      if(sink!=='creating' || setter!=='called')
        blocked('Native file section rendering did not consume the registered encoder. '+JSON.stringify({outcome,sink,setter}));
      record('SetRenderLastError',['native render diagnostic'],null);
      return {outcome,sink,setter};
    });

  await probe('windows-audit-sdk-preview-fade-nonloop',['StartPreviewFade'],
    'Measures decoded output samples from a long non-looping preview before and after the SDK fade.',async sdk=>{
      const direct=operation=>reference('probe-audit-preview '+operation);
      const nativeState=async()=>(await direct('read')).split(' ').map(Number);
      const meter=async()=>(await direct('meter-read')).split(' ').map(Number);
      const peak=async()=>(await meter())[1];
      const sustained=await native('PCM_Source_CreateFromFile',directory+'/sdk-audit-sustained.wav');
      let preview;
      try {
        same(await direct('meter-start'),'registered','sample post-output meter registered');
        await native('SetEditCurPos',0,false,false);
        await native('OnPlayButton');
        await until(()=>native('GetPlayState'),state=>(state&1)!==0,'project audio transport started');
        check(Number(await direct('track-ex-nonloop'))>0,'native non-looping track preview started');
        const [frame,before]=await until(meter,value=>value[0]>0 && value[1]>.0001,'native audio output');
        const [position]=await nativeState();
        const status=Number(await direct('fade-out'));
        const [afterFrame,after]=await meter();
        let faded=after;
        for(let i=0;i<12 && faded>=before*.1;++i) {
          await new Promise(resolve=>setTimeout(resolve,50));
          faded=await peak();
        }
        await direct('stop');
        if(status<=0 || faded>=before*.1) blocked(
          'Native non-looping track fade: '+JSON.stringify({position,frame,before,status,afterFrame,after,faded}));
        await until(peak,value=>value<.0001,'silent native preview');
        const started=await native('PlayTrackPreview2Ex',0,{source:sustained,track:target,loop:false,volume:.01},1,-1);
        preview=started.out.preview;
        check(preview,'live bridge non-looping preview');
        const active=await until(peak,value=>value>.0001,'bridge track signal');
        same(await sdk('StartPreviewFade',0,preview,.15,2),status,'SDK fade-out status');
        const quiet=await until(peak,value=>value<active*.1,'bridge fade reaches silence');
        return {nativeBefore:before,nativeAfter:faded,before:active,after:quiet};
      } finally {
        await direct('stop');
        await direct('meter-stop');
        if(preview) await reaper.native.release(preview);
        await native('PCM_Source_Destroy',sustained);
        await native('OnStopButton');
      }
    });

  await probe('windows-audit-sdk-osc-bundle-extent',['SendLocalOscMessage'],
    'Routes short OSC messages on both sides of the 1024-byte packet boundary with native C++.',async sdk=>{
      const reset=async()=>{
        await native('SetMediaTrackInfo_Value',track,'B_MUTE',0);
        await native('GetSetMediaTrackInfo_String',track,'P_NAME','SDK OSC baseline',true);
      };
      const read=async()=>({
        mute:await native('GetMediaTrackInfo_Value',track,'B_MUTE'),
        name:(await native('GetSetMediaTrackInfo_String',track,'P_NAME',null,false)).out.stringNeedBig,
      });
      const direct=[];
      for (const [kind,extent] of [['bundle-pair',0],['bundle-pair',36],['multi',32],['multi',1100]]) {
        await reset();
        const size=Number(await reference('probe-osc-size '+kind+' '+extent));
        direct.push({kind,size,...await read()});
      }
      const bundle=direct[0].name==='SDK OSC bundle tail' && direct[0].mute===1 &&
        direct[1].name==='SDK OSC bundle tail' && direct[1].mute===1;
      const multi=direct[2].mute===1 && direct[3].mute===1;
      if(!bundle && !multi)
        blocked('No native oversized OSC effect was verified: '+JSON.stringify(direct));
      const field=text=>{
        const output=Array.from(new TextEncoder().encode(text));
        do {output.push(0);} while(output.length%4);
        return output;
      };
      const packet=bundle ? [...field('#bundle'),0,0,0,0,0,0,0,1] :
        [...field('/track/1/mute'),...field(',fs'),63,128,0,0,...field('x'.repeat(1100))];
      const append=element=>packet.push(0,0,element.length>>8,element.length&255,...element);
      if(bundle) {
        append([...field('/track/1/mute'),...field(',f'),63,128,0,0]);
        for(let i=0;i<36;++i) append([...field('/sdk-audit-padding'),...field(',i'),0,0,0,0]);
        append([...field('/track/1/name'),...field(',s'),...field('SDK OSC bundle tail')]);
      }
      const expected=direct[bundle?1:3];
      same(packet.length,expected.size,'identical packet extent');
      await reset();
      const handler=await native('CreateLocalOscHandler',null,'queue');
      check(handler,'local OSC handler');
      try {
        await sdk('SendLocalOscMessage',handler,packet,packet.length);
        same(await read(),{mute:expected.mute,name:expected.name},'native OSC payload routed');
        return {bytes:packet.length,...await read()};
      } finally { await native('DestroyLocalOscHandler',handler); }
    });

  await probe('windows-audit-sdk-osc-bundle-depth',['SendLocalOscMessage'],
    'Checks whether REAPER routes nested bundles with an actual change to a track.',async sdk=>{
      const nativeResults=[];
      for(const depth of [1,2,17,32]) {
        await native('SetMediaTrackInfo_Value',track,'B_MUTE',0);
        const bytes=Number(await reference('probe-osc-size nested '+depth));
        same(bytes,24+20*depth,'native nested bundle size');
        nativeResults.push({depth,bytes,mute:await native('GetMediaTrackInfo_Value',track,'B_MUTE')});
      }
      if(nativeResults[0].mute!==1 || !nativeResults.slice(1).some(result=>result.mute===1))
        blocked('No native nested OSC effect: '+JSON.stringify(nativeResults));
      const bundle=[35,98,117,110,100,108,101,0,0,0,0,0,0,0,0,1];
      for(const result of nativeResults.slice(1).filter(result=>result.mute===1)) {
        let packet=[47,116,114,97,99,107,47,49,47,109,117,116,101,0,0,0,44,102,0,0,63,128,0,0];
        for(let i=0;i<result.depth;++i) packet=[...bundle,0,0,packet.length>>8,packet.length&255,...packet];
        await native('SetMediaTrackInfo_Value',track,'B_MUTE',0);
        const handler=await native('CreateLocalOscHandler',null,'queue');
        try {
          await sdk('SendLocalOscMessage',handler,packet,packet.length);
          same(await native('GetMediaTrackInfo_Value',track,'B_MUTE'),result.mute,'native nested mute effect');
        } finally { await native('DestroyLocalOscHandler',handler); }
      }
      return {nativeResults};
    });
}
