export async function windowsAuditCases({track, target, item, take},
  {probe, native, check, near, same, until, blocked, audioTake, reference, directory, messageCases, inputDialogTitle,
   menuPrefixes, midiLoopback, resourceMethod}) {
  const handle = object => object?.handle;
  const name = 'Windows SDK acceptance';

  const hashBytes=bytes=>{
    let hash=2166136261;
    for (const byte of bytes) hash=Math.imul(hash^byte,16777619);
    return hash>>>0;
  };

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
  const bitmapDigest=pixels=>pixels.reduce((hash,pixel)=>Math.imul(hash^pixel,16777619)>>>0,2166136261);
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
  const compareIcon=(actual,referenceResult)=>{
    if(referenceResult==='absent') { same(actual,null,'missing icon'); return null; }
    check(actual?.present,'named SDK icon exists');
    if(referenceResult==='present') return {present:true};
    const {width,height,preview}=actual.bitmap;
    same([width,height,preview.width,preview.height,hashBytes(preview.pixels)],referenceResult.split(' ').map(Number),
      'icon dimensions and native sampled pixels');
    return {width,height,pixels:preview.pixels.length};
  };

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

  await probe('windows-audit-color-indexes',['GetColorTheme'],
    'Compares all newly enabled SDK color indices with C++ and rejects pointer-valued indices.',async sdk=>{
      const colors=[];
      for(const index of [80,81,103,104]) {
        const fallback=-713;
        const expected=Number(await reference(`probe-audit-color-index ${index} ${fallback}`));
        check(Number.isInteger(expected),'C++ color value');
        const value=await sdk('GetColorTheme',index,fallback);
        same(value,expected,'SDK color '+index);
        colors.push({index,value});
      }
      for(const index of [-1,-2]) same(await sdk('GetColorTheme',index,0).then(()=>null,e=>e.code),
        'INVALID_ARGUMENT','pointer-valued color index');
      check(colors.some(({value})=>value!==-713),'real theme colors');
      return colors;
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
      let second;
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
        return {event,value:expected,nativeExclusion:[1,1,0],managedExclusions:[[0,1,1],[1,0,1]],removed};
      } finally {
        if(second) await reaper.native.release(second).catch(()=>{});
        await reaper.native.release(first).catch(()=>{});
      }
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
        for (const [start,end] of [[0,0],[0,.5],[.375,.625]])
          same(await sdk('CalculateNormalization',source,2,-12,start,end).then(()=>null,e=>e.code),
            'INVALID_ARGUMENT','snapshot interval guard');
        return {duration:.5,gains,fullFileGain:direct[2],overBudgetRejected:true};
      } finally { await reaper.native.release(source); }
    });

  await probe('windows-audit-normalization-empty',['CalculateNormalization'],
    'Rejects ambiguous equal bounds on a snapshot exceeding the bounded scan budget.',async (sdk,mode,record)=>{
      const source=await native('PCM_Source_CreateFromFile','sdk-normalization.wav');
      try {
        const args=[source,2,-12,.125,.125];
        const result=await sdk('CalculateNormalization',...args).then(()=>null,e=>e.code);
        same(result,'INVALID_ARGUMENT','equal bounds on a longer snapshot');
        record('CalculateNormalization',args,{error:result});
        return {equalBoundsRejected:true};
      } finally { await reaper.native.release(source); }
    });

  for (const [label,api] of [['double','CalculatePeaks'],['float','CalculatePeaksFloatSrcPtr']])
    await probe('windows-audit-peaks-managed-'+label,[api],
      'Compares stereo peaks read from a managed PCM buffer above the inline limit with C++.',async sdk=>{
        const expected=JSON.parse(await reference('probe-peaks-managed '+label));
        check(expected[1]===2 && expected[2].length===4 && expected[2][2]>.5,'native two-channel extrema');
        const frames=16384, count=2*frames, width=label==='float' ? 4 : 8;
        const buffer=await native('realloc_cmd_register_buf',[],count*width);
        const config={channels:2,rate:48000*2/frames,start:.75,points:2,sampleRate:48000};
        const input={channels:2,rate:48000,start:.75,samples:{buffer,frames}};
        const stage=new Uint8Array(16384);
        const view=new DataView(stage.buffer);
        try {
          for (let pos=0;pos<count*width;pos+=stage.length) {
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
      const count=32,width=32768,capacity=count*width;
      const large=await native('realloc_cmd_register_buf',[],capacity);
      try {
        for (let i=0;i<count;++i) {
          await native('method',large,'WriteBytes',i*width,[(count-1-i)>>1]);
          await native('method',large,'WriteBytes',(i+1)*width-1,[i+64]);
        }
        const sorted=await sdk('__mergesort',large,count,width,fields,null);
        same(sorted.out.base,large,'1 MiB managed handle');
        const order=[];
        for (let i=0;i<count;++i) {
          order.push(...await native('method',large,'ReadBytes',i*width,1));
          order.push(...await native('method',large,'ReadBytes',(i+1)*width-1,1));
        }
        same(order,largeOrder,'C++ record order, stable tags and record tails at 1 MiB');
        same(await sdk('__mergesort',large,count+1,width,fields,null).then(()=>null,e=>e.code),
          'INVALID_ARGUMENT','extent beyond 1 MiB');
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
        check(await native('realloc_cmd_ptr',buffer,capacity,70000),'grow the document buffer above 64 KiB');
        const large=await sdk('GetTrackMIDILyrics',track,2,buffer,70000);
        same([large.returnValue,large.out.bufOutWantNeedBig],[true,text],'same handle at a 70000-byte capacity');
        return {length:text.length,hostSize:size,digest:digest>>>0,capacity,reused:true,largeCapacity:70000};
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
    'Verifies 16 input fields, a custom delimiter, and a distinct cancellation result.', async sdk => {
      if (!inputDialogTitle) blocked('Requires the Windows native dialog fixture.');
      const fields = Array.from({length:16},(_,index)=>'Field '+(index+1));
      const values = fields.map((_,index)=>String(index+1)).join('|');
      const captions = [...fields,'separator=|'].join(',');
      const accepted = await sdk('GetUserInputs',inputDialogTitle,16,captions,values,256);
      same([accepted.returnValue,accepted.out.retvals_csv],[true,values],'accepted input values');
      const cancelled = await sdk('GetUserInputs',inputDialogTitle,16,captions,values,256);
      same(cancelled.returnValue,false,'cancelled input dialog');
      return {fields:16,values,cancelled:true};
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

  const bulkCapacity = 1024*1024;
  const bulkLength = 96*1024;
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
    for (let offset=0; offset<bytes.length; offset+=4096)
      await writeBytes(buffer,start+offset,bytes.subarray(offset,offset+4096));
  };
  const hashBuffer = async (buffer,length) => {
    let hash=2166136261;
    for (let offset=0; offset<length; offset+=4096)
      hash=checksum(await readBytes(buffer,offset,Math.min(4096,length-offset)),hash);
    return hash;
  };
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
  const seedBulkText = async () => {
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
      check(await native('MIDI_SetAllEvts',take,buffer,record.length),'seed one 96 KiB MIDI text event');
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
      same(tooLarge,'INVALID_ARGUMENT','capacity beyond 1 MiB rejected');
      return {bytes:expected[1],hash:expected[2],position:expected[3],type:expected[4]};
    } finally { await releaseBuffer(output); }
  };

  await probe('windows-audit-midi-bulk-stream', ['MIDI_GetAllEvts'],
    'Reads an actual large packed MIDI stream into a document buffer and compares the C++ bytes and short-buffer result.',
    async sdk=>withBulkTake(async()=>{
      await seedBulkText();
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
      'Reads a 96 KiB MIDI event into a managed buffer and compares each returned byte with the SDK checksum.',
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
    'Matches C++ file extensions for two installed encoder tags and rejects an invalid tag.',async sdk=>{
      const pairs=[];
      for (const [tag,suffix] of [['evaw','wav'],['calf','flac']]) {
        const expected=await reference('probe-audit-sink-extension '+tag);
        const ext=await sdk('PCM_Sink_GetExtension',Array.from(bytesFor(tag)),4);
        check(ext?.toLowerCase().endsWith(suffix),'extension for '+tag);
        same(ext,expected,'native encoder extension');
        pairs.push({tag,extension:ext});
      }
      const invalidTag=await sdk('PCM_Sink_GetExtension',[0,0,0,0],4).then(()=>null,e=>e.code);
      same(invalidTag,'INVALID_ARGUMENT','encoder tag validation');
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
        for(const field of kind==='render'?['sink']:['action','entered','hook'])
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
}
