"""Semantic constraints that the SDK's C++ types alone cannot express."""
import re

if __package__:
    from .native_config_fields import CONFIG_MASTER_FIELDS, CONFIG_PROJECT_OFFSET_FIELDS, config_fields
else:
    from native_config_fields import CONFIG_MASTER_FIELDS, CONFIG_PROJECT_OFFSET_FIELDS, config_fields

IDENTITY = {
    "MediaTrack*": "GetTrackGUID", "MediaItem*": "GetSetMediaItemInfo_String",
    "MediaItem_Take*": "GetSetMediaItemTakeInfo_String", "TrackEnvelope*": "GetSetEnvelopeInfo_String",
    "ProjectMarker*": "GetSetRegionOrMarkerInfo_String",
}
OWNERS = {"AudioAccessor*": "DestroyAudioAccessor", "LICE_IBitmap*": "LICE__Destroy", "LICE_IFont*": "LICE__DestroyFont",
          "MIDI_eventlist*": "MIDI_eventlist_Destroy", "PCM_source*": "PCM_Source_Destroy", "joystick_device*": "joystick_destroy"}
OBJECTS = {*IDENTITY, *OWNERS, "ReaProject*", "KbdSectionInfo*"}
NUMBERS = {"int", "unsigned int", "double", "float", "bool", "INT64", "LICE_pixel", "char", "UINT"}
# New signatures in these families require an explicit host or resource contract.
RESTRICTIONS = [
    (r"kbd_formatKeyName", "UNBOUNDED_BUFFER", "The writable key-name string has neither a byte capacity nor a documented maximum length."),
    (r"GetItemEditingTime2", "UNOWNED_EDIT_SOURCE", "which_itemOut returns a transient media source without its owning take or a stable identity across edit gestures."),
    (r"__mergesort|.*RegHardwareHook|screenset_register.*", "NATIVE_CALLBACK", "Requires a native callback and caller-owned storage that can outlive the call."),
    (r"ExecProcess|.*OnCommand.*|kbd_(?:OnMainActionEx|OnMidi.*|ProcessActionsMenu|processMidiEventActionEx|RunCommandThroughHooks)|OscLocalMessageToHost|CSurf_OnOscControlMessage2?|AddRemoveReaScript|StuffMIDIMessage|ArmCommand|SetMouseModifier", "ACTION_DISPATCH", "Can execute actions, scripts or external commands outside the document grant."),
    (r"(?:Main_(?:openProject|SaveProject.*)|InsertMedia(?:Section)?|OpenColorThemeFile|OpenMediaExplorer|file_exists|EnumerateFiles|EnumerateSubdirectories|RecursiveCreateDirectory|RenderFileSection|PCM_Sink_Create.*|PCM_Source_CreateFromFile.*|LICE_LoadPNG|PeakBuild_Create.*|GetSetTrackMIDISupportFile|.*FX_SetPreset|image_resolve_fn|resolve_fn2?|relative_fn|GetPeakFileName.*)", "FILESYSTEM_ACCESS", "Accepts a host filesystem path or changes files outside the document's resource scope."),
    (r".*StateChunk|GetSet(?:Track|Item|Envelope|Object)State2?|GetSetProjectInfo_String|.*config_var.*|SetRenderLastError", "UNSCOPED_STATE", "Provides unscoped access to serialized state, extension namespaces or host configuration."),
    (r"Audio_(?:Init|Quit)|midi_(?:init|reinit)|.*SendMIDIMessageToHardware|CreateMIDI(?:Input|Output)|SendLocalOscMessage|CreateLocalOscHandler|DestroyLocalOscHandler|reduce_open_files|update_disk_counters", "DEVICE_OR_PROCESS_STATE", "Operates on process-wide devices, external I/O or host-managed file handles."),
    (r"Undo_(?:BeginBlock2?|EndBlock2?)|PreventUIRefresh|MIDI_DisableSort", "UNBALANCED_STATE", "Requires a matching host operation across calls, including after cancellation."),
    (r"(?:Undo_Do(?:Undo|Redo)2|Undo_SetCurPos|SelectProjectInstance|GetCurrentProjectInLoadSave|GetSubProjectFromSource)", "PROJECT_SCOPE", "Can replace the active object graph or access another project outside this epoch."),
    (r"ShowMessageBox|MB|APITest|GetUser(?:Inputs|FileName.*)|GR_SelectColor|PromptForAction|.*ShortcutDialog|EditTempoTimeSigMarker|ShowPopupMenu|PCM_Sink_ShowConfig|ViewPrefs|ShowActionList", "MODAL_UI", "Enters host UI with an unbounded wait for user input on the main thread."),
    (r"screenset_unregister(?:ByParam)?", "FOREIGN_REGISTRATION", "Can unregister host screensets owned by another extension."),
    (r"AddCustomizableMenu|AddExtensionsMainMenu|DuplicateCustomizableMenu|DeleteActionShortcut|ThemeLayout_Set.*|SetThemeColor|Dock_UpdateDockID|ReaScriptError", "APPLICATION_STATE", "Changes host UI configuration or another extension's execution context."),
    (r"plugin_.*|FreeHeapPtr|realloc_cmd_.*|ValidatePtr2?|projectconfig_var_.*|GetIconThemePointer.*|GetColorThemeStruct|GetIconThemeStruct|GetColorTheme|GetSet(?:MediaItemTake|MediaItem|MediaTrack|TrackSend)Info", "NATIVE_MEMORY", "Exposes native addresses, host memory layouts or caller-supplied storage."),
    (r"CalcMediaSrcLoudness", "MODAL_RENDER", "Starts a dry-run render and opens the host statistics interface."),
    (r"CalculateNormalization", "UNBOUNDED_AUDIO_SCAN", "Scans a caller-selected source interval synchronously with no cancellation callback."),
    (r"SetMediaItemTake_Source", "OWNERSHIP_TRANSFER", "Transfers a possibly shared source into a take. The SDK leaves disposal of its previous source to the caller."),
    (r"PCM_Source_BuildPeaks", "FILESYSTEM_ACCESS", "Builds peak files and retains intermediate state across multiple calls."),
    (r"PCM_Sink_GetExtension", "PLUGIN_BINARY_STATE", "Passes an opaque sink-specific configuration blob to a plug-in decoder."),
]
TYPE_RISKS = {
    "void*": "The SDK erases the pointee type and lifetime.",
    "HWND": "Native windows can be destroyed and recycled outside the document.",
    "HMENU": "A native menu has an independent UI lifetime.",
    "KbdSectionInfo*": "An extension may unregister the action section and reuse its address.",
    "IReaperControlSurface*": "The SDK expects a registered native control-surface instance.",
    "PCM_source*": "Sources can be shared, replaced, nested or owned by a decoder without a stable SDK identity.",
    "PCM_sink*": "A sink owns output I/O and requires a native writer and finalization contract.",
    "LICE_IBitmap*": "Bitmap storage may alias a native surface and the drawing ABI requires trusted dimensions and coordinates.",
    "LICE_IFont*": "The font interface retains native font and drawing-context resources.",
    "joystick_device*": "This interface owns a system input device outside the document grant.",
    "preview_register_t*": "The audio engine retains this structure and its synchronization objects across calls.",
    "MIDI_eventlist*": "The event list exposes mutable variable-length native records.",
    "PCM_source_peaktransfer_t*": "The structure embeds caller-owned sample and peak buffers.",
    "PCM_source_transfer_t*": "The transfer structure embeds audio and MIDI pointers.",
    "HDC": "The drawing context exposes a native device surface without document ownership.",
    "HFONT": "A platform font handle can be deleted and reused by its OS owner.",
    "HINSTANCE": "The module handle designates executable code and its native resource table.",
    "REAPER_PeakGet_Interface*": "The peak reader retains decoder and disk I/O state and exposes results through native transfer buffers.",
    "IReaperPitchShift*": "Its virtual methods expose raw writable sample storage and require a native client to commit each block.",
    "REAPER_Resample_Interface*": "Its virtual interface returns writable sample pointers with a separate commit/resample protocol.",
    "WDL_VirtualWnd_BGCfg*": "The background descriptor embeds a native bitmap and toolkit-owned layout state.",
    "INT_PTR": "This integer can also designate a native pointer.",
    "ISimpleMediaDecoder*": "Requires a caller-supplied native decoder implementation.",
}
READ = re.compile(r"(?:Get(?!Set)|Count|Enum|Is|Has|Any|Find|TimeMap|Scale(?:To|From)|(?:Track|Take)FX_(?:Get|Format)|MIDI_(?:Get|Enum|Count)|Envelope_(?:Get|Evaluate|Format)|Master_(?:Get|Normalize)|Undo_(?:Get|Is|Can)|Audio_(?:Is)|CSurf_(?:Get|Num|Track)|(?:DB2SLIDER|SLIDER2DB)|Track_GetPeakInfo|format_|parse|Color(?:To|From)|mk(?:vol|pan)|guidToString|stringToGuid|genGuid|APIExists|TakeIsMIDI|MediaItemDescendsFromTrack|NamedCommandLookup|ReverseNamedCommandLookup|SnapToGrid|time_precise|LocalizeString|Menu_GetHash|ThemeLayout_Get|ResolveWildcards|LICE_(?:ClipLine|CombinePixels)|PCM_Sink_Enum|Resample_Enum|Create(?:Track|Take)AudioAccessor|DestroyAudioAccessor|AudioAccessor)")
MUTATING_GET = {"GetFXEnvelope", "TakeFX_GetEnvelope", "TrackFX_GetEnvelope", "TrackFX_GetEQ", "TrackFX_GetByName", "Track_GetPeakHoldDB"}

def constrained_contract(e):
    """Narrow a polymorphic SDK contract before checking its ABI."""
    name, ps = e["name"], e["parameters"]
    def limit(detail, *, read=True, grant=0):
        e.update(constraint=detail, extraGrant=grant, restrictedRead=read)
        return True
    dialogs = {"ShowMessageBox", "MB", "GetUserInputs", "GetUserFileName", "GetUserFileNameForRead",
               "GR_SelectColor", "APITest", "EditTempoTimeSigMarker", "ViewPrefs", "ShowActionList",
               "PitchShiftSubModeMenu", "DoActionShortcutDialog"}
    actions = {"Main_OnCommand", "Main_OnCommandEx", "KBD_OnMainActionEx", "CrossfadeEditor_OnCommand",
               "MIDIEditor_OnCommand", "MIDIEditor_LastFocused_OnCommand", "kbd_RunCommandThroughHooks",
               "kbd_ProcessActionsMenu", "CSurf_OnOscControlMessage", "CSurf_OnOscControlMessage2",
               "OscLocalMessageToHost", "ArmCommand", "SetMouseModifier", "DeleteActionShortcut",
               "ShowPopupMenu", "Undo_DoUndo2", "Undo_DoRedo2", "Undo_SetCurPos",
               "kbd_OnMidiEvent", "kbd_OnMidiList", "kbd_processMidiEventActionEx","kbd_translateAccelerator"}
    if name in dialogs | actions:
        for p in ps:
            if p["type"] == "HWND":
                p["windowRole"] = "MIDIEditor_GetActive" if name == "MIDIEditor_OnCommand" else "any"
                p["nullable"] = True
            if p["type"] == "HMENU":
                p["encoding"] = "menu-role"
            if p["type"] == "MIDI_event_t*":
                p["encoding"] = "midi-event"
            if p["type"]=="MSG*": p["encoding"]="keyboard-message"
        if name in {"CSurf_OnOscControlMessage", "CSurf_OnOscControlMessage2"}:
            ps[1]["nullable"] = True
        if name == "CSurf_OnOscControlMessage2":
            ps[2]["nullable"] = True
        if name == "kbd_RunCommandThroughHooks":
            ps[1].update(direction="inout", optionalWriteback=True)
        if name in {"ShowMessageBox","MB"}:
            ps[2]["bounds"] = [0,5]
        if name == "GetUserInputs":
            ps[1]["bounds"] = [1,16]
        if name == "GetUserFileName":
            ps[0]["bounds"] = [0,3]
        if name == "GetUserFileNameForRead":
            ps[0].update(fixedCapacity=4096, direction="inout", encoding="utf8")
        if name == "ShowPopupMenu":
            ps[4].update(encoding="object-handle", nullable=True, allowedTypes=["MediaTrack*", "MediaItem*"])
            e["adapterRequires"]=["ValidatePtr2","GetTrackGUID","GetSetMediaItemInfo_String"]
        if name == "SetMouseModifier":
            ps[1]["values"] = [-1, *range(16), *range(1024,1040)]
        e["hostInteraction"] = True
        if name in actions:
            return limit("Dispatches in the authorized host action context. Actions may open dialogs, run installed scripts or change projects.", grant=256, read=False)
        return limit("Opens REAPER's native UI on the main thread and returns its SDK result. User interaction is outside the JavaScript execution budget.", grant=16, read=name not in {"EditTempoTimeSigMarker","DoActionShortcutDialog","ViewPrefs"})
    if name == "plugin_getapi":
        e["returnEncoding"] = "sdk-function"
        return limit("Returns an accessible SDK function name. Host configuration access supports {name,mode:'present'}. With host configuration, Native write and registration access, {name,mode:'invoke',args} invokes a bound SDK function or this document's live export. Pass sdkName only for an alias resolving to the same live SDK function address, or provider for a published extension ABI.")
    if name == "Undo_GetEntryTime":
        e["adapterRequires"]=["GetAppVersion"]
        return limit("Converts the REAPER 7.86 native time_t result to SDK seconds. Other host versions use the declared double ABI.")
    if name == "SetRegionOrMarkerInfo_Value":
        e["adapterRequires"]=["GetAppVersion"]
        return limit("Converts the REAPER 7.86 native boolean result to SDK numeric success. Other host versions use the declared double ABI.",read=False)
    if name == "GetSetRegionOrMarkerInfo":
        ps[3]["encoding"]="property-value"
        e.update(returnEncoding="marker-value",adapterRequires=["GetRegionOrMarkerInfo_Value","SetRegionOrMarkerInfo_Value","GetSetRegionOrMarkerInfo_String"])
        return limit("Uses typed marker properties. Null reads the current value. A supplied value requires write access.")
    if name == "RecursiveCreateDirectory":
        ps[0]["encoding"] = "app-path"
        ps[1]["encoding"] = "size-t"
        return limit("Creates an entry-relative directory or forwards a native path with host file access. Accepts an unsigned size_t for the SDK's ignored argument.", grant=1024, read=False)
    if name in {"Undo_BeginBlock", "Undo_BeginBlock2", "Undo_EndBlock", "Undo_EndBlock2"}:
        e["undoMode"] = "begin" if "Begin" in name else "end"
        e["adapterRequires"] = ["Undo_BeginBlock2","Undo_EndBlock2","ValidatePtr2"]
        if e["undoMode"] == "end":
            e["hostInteraction"] = True
        if name.endswith("2"):
            ps[0]["nullable"]=True
        return limit("Balances each project's nested blocks for the current document. Project-specific forms can interleave blocks across live project tabs. Cancellation and teardown close outstanding levels.", read=False)
    if name in {"Undo_OnStateChange", "Undo_OnStateChange2", "Undo_OnStateChange_Item",
                "Undo_OnStateChangeEx", "Undo_OnStateChangeEx2"}:
        e["hostInteraction"] = True
        return limit("Forwards SDK state flags and object arguments. The host time spent capturing undo state is accounted for separately.", read=False)
    if name in {"OnPlayButton", "OnPlayButtonEx", "OnStopButton", "OnStopButtonEx",
                "OnPauseButton", "OnPauseButtonEx", "CSurf_OnPlay", "CSurf_OnStop", "CSurf_OnPause",
                "CSurf_OnSoloChange", "CSurf_OnSoloChangeEx", "TrackFX_CopyToTrack", "TrackFX_CopyToTake",
                "TakeFX_CopyToTrack", "TakeFX_CopyToTake", "TrackFX_Show", "TrackFX_SetOpen",
                "TakeFX_Show", "TakeFX_SetOpen", "TrackFX_GetEQ", "CrossfadeEditor_Show", "SetCursorContext",
                "CreateNewMIDIItemInProj", "ApplyNudge", "TrackFX_AddByName", "TakeFX_AddByName", "TrackFX_Delete", "TakeFX_Delete",
                "TrackFX_SetEnabled", "TrackFX_SetOffline", "TrackFX_SetNamedConfigParm", "TakeFX_SetNamedConfigParm"}:
        e["hostInteraction"] = True
        return limit("Forwards SDK arguments on the main thread. Time spent synchronizing the host is accounted for separately.", read=False)
    if name == "PreventUIRefresh":
        return limit("Accepts signed SDK refresh deltas and balances each document's count. The host resumes refresh when the last document hold is released.", grant=16, read=False)
    if name == "projectconfig_var_getoffs":
        return limit("Returns the SDK project setting index and size under the host configuration grant.", grant=512)
    if name == "get_config_var":
        e.update(returnEncoding="config-value",configFields=config_fields(),
                 configMasterFields=CONFIG_MASTER_FIELDS,configProjectOffsetFields=CONFIG_PROJECT_OFFSET_FIELDS)
        return limit("Copies verified scalar, text and binary configuration fields. The active metronome PCM source uses a borrowed handle. Checks the SDK byte count and active-project storage before copying. Verified metronome settings use SDK project offsets, and master-track offsets must also resolve to the documented track properties. Returns null for absent fields and rejects live fields without a verified layout. Use get_config_var_string for other INI values.",grant=512)
    if name == "update_disk_counters":
        return limit("Reports I/O for a document-owned PCM source or sink. Accepts byte counts and the SDK write-error sentinels.",grant=512,read=False)
    if name == "set_config_var_string":
        ps[2]["bounds"]=[0,3]
        e["adapterRequires"]=["get_config_var_string"]
        return limit("Shared state access allows SDK configuration strings. Other callers can update existing non-internal numeric settings.",grant=512,read=False)
    if name == "projectconfig_var_addr":
        e.update(returnEncoding="metronome-source",adapterRequires=["projectconfig_var_getoffs","GetProjectStateChangeCount"])
        return limit("Returns a borrowed metronome source or copies typed project configuration at verified SDK offsets. With Native write access, use {offset,value} to update supported grid, metronome, ripple editing, project time and measure offsets, sample-rate and render settings, including RENDER_SETTINGS at projrenderstems and RENDER_ADDTOPROJ at projrenderaddtoproj. With Native action access, autoxfade and projshowgrid accept 0 or 1 for automatic crossfades and grid visibility respectively, preserving all other flags. projgroupover takes 0 or 1 (1 disables item grouping). projsellock accepts a full mask. The master switch (0x4000) and options 0–12 may change together. Preserve all other bits. projgridframe accepts a complete mask. Use 0 (normal), 1 (frame) or 64 (measure), optionally combined with 8 (swing). An explicit inactive project requires host file access and leaves the foreground toggle unchanged. projrecmode accepts 0 for selected-item auto-punch, 1 for normal recording and 2 for time-selection auto-punch. projmeasoffs accepts an integer from -1000000 to 1000000. projbpm accepts 1 to 960 BPM. With a tempo map, stop playback. The first marker must be at zero and match the base tempo. When the edit cursor is elsewhere, the first marker is updated directly, preserving its time signature and ramp. projmaxlen sets the time limit in seconds and projmaxlenuse enables it with 1 or disables it with 0. For timecode, projfrbase accepts an integer from 1 to 10000 and projfrdrop accepts 0 for integer, 1 for fractional drop-frame or 2 for fractional non-drop-frame.",grant=512)
    if name == "WDL_VirtualWnd_ScaledBlitBG":
        ps[1].update(encoding="bitmap-background",nullable=True)
        e["adapterRequires"]=["LICE__GetWidth","LICE__GetHeight"]
        for p in ps[2:10]:
            p["bounds"]=([-2147483648,2147483647] if p["name"].endswith(("x","y"))
                         else [0 if p["name"].startswith("clip") else 1,2147483647])
        ps[11]["values"]=[(skip<<28)|flags|mode for skip in range(8) for mode in range(6)
                          for flags in (0,0x100,0x10000,0x10100,0x20000,0x20100,0x30000,0x30100)]
        return limit("Blits owned bitmaps. Accepts a source handle or {bitmap,margins?,outside?,alphaFlags?} with WDL's blend, filter and region flags. Gain follows the LICE_ScaledBlit fixed-point bounds. For whole backgrounds with bilinear filtering, copy, add and dodge can use the source alpha bound on nonoverlapping bitmaps, including mixed unscaled software and owned system bitmaps with valid physical pixel extents. Setting the low 16 bits of alphaFlags selects constant-alpha bounds for whole and sliced backgrounds. Large sliced destinations redistribute inner margins before advisory scaling and clip visible bands, including overlapping inner margins. The blits and coordinates must fit signed arithmetic limits.")
    if name == "PCM_Source_BuildPeaks":
        ps[1]["bounds"] = [0,2]
        return limit("Builds peaks for an owned source. With host file access, supported borrowed audio sources, file-backed Opus, REX files with up to one SECTION layer and validated MIDI take sources use independent decoders. A file-backed VIDEO source with up to sixteen SECTION layers can build audio peaks when the original and its independent duplicate report the same available audio configuration. The default SECTION limit is 20 layers. WAVE, Opus and WavPack support 22 on macOS and Linux. The lower REX and VIDEO limits above still apply. Finalize with mode 2 or release the active build. Stale borrowed builds are reclaimed before a new borrowed build starts.", grant=64)
    if name == "PCM_Source_CreateFromSimple":
        ps[0]["encoding"]="pcm-decoder"
        ps[1]["encoding"]="pcm-decoder-filename"
        return limit("Creates a PCM source from managed interleaved samples, an entry-relative WAV snapshot, or {nativeDecoder:id} from a published native factory. A native decoder filename requires host file access.",grant=64)
    if name == "MIDI_DisableSort":
        e["adapterRequires"] = ["MIDI_Sort"]
        return limit("Defers sorting on the validated take until MIDI_Sort or document teardown.",read=False)
    if name == "FreeHeapPtr":
        ps[0].update(encoding="object-handle",allowedTypes=["SDK heap allocation"])
        e["destroy"]=True
        return limit("Releases only this document's allocation returned by GetSetObjectState or GetSetObjectState2.")
    if name in {"SetTrackStateChunk","SetItemStateChunk","SetEnvelopeStateChunk"}:
        if name == "SetItemStateChunk":
            e["hostInteraction"] = True
        return limit("Replaces the validated object's serialized project state under the project I/O and write grants. State may reference media and plug-ins.",grant=1024,read=False)
    if name in {"CreateMIDIInput","CreateMIDIOutput"}:
        output = name == "CreateMIDIOutput"
        e.update(virtualDestructor=True,hostInteraction=True,
                 adapterRequires=["GetNumMIDIOutputs" if output else "GetNumMIDIInputs"])
        if output:
            ps[2].update(encoding="midi-delay",nullable=True)
        detail=("An out-of-range output ID returns null. Streaming output accepts a persistent timing value, updated through SetStreamDelay in hundredths of a millisecond." if output else
                "An out-of-range input ID returns null. GetReadBuf copies the current MIDI input buffer, optionally by byte cursor and event count.")
        return limit("Opens an enumerated device. "+detail,grant=512,read=False)
    if name == "MarkTrackItemsDirty":
        ps[0]["nullable"] = ps[1]["nullable"] = True
        return limit("Accepts SDK track and item arguments, including two nulls. When a track is supplied, the host ignores the item.", read=False)
    if name in {"PeakBuild_Create","PeakBuild_CreateEx","PeakGet_Create"}:
        e["virtualDestructor"] = True
        for p in ps:
            if p["name"] == "src": p.update(nullable=True,encoding="peak-build-source")
            if p["name"] == "fn": p["encoding"] = "app-path"
            if p["name"] == "srate": p["bounds"] = [1000,768000]
            if p["name"] == "nch": p["bounds"] = [1,64]
            if p["name"] == "flags": p["bounds"] = [0,1]
        if name == "PeakGet_Create":
            return limit("Opens a peak cache. The host-files grant permits a host path.",grant=1024,read=False)
        e["hostInteraction"] = True
        return limit("On success, consumes an idle owned source. Pass {copy:source} with host file access to transfer an independent file-backed decoder. A null source accepts sample planes.",grant=1024,read=False)
    if name in {"PCM_Sink_Create","PCM_Sink_CreateEx","PCM_Sink_CreateMIDIFile","PCM_Sink_CreateMIDIFileEx","PCM_Sink_GetExtension"}:
        e["adapterRequires"] = ["PCM_Sink_Enum"]
        if name != "PCM_Sink_GetExtension": e["virtualDestructor"] = True
        for p in ps:
            if p["name"] == "filename": p["encoding"] = "app-path"
            if p["name"] in {"cfg","data"}: p["codecTag"] = True
            if p["name"] == "nch": p["bounds"] = [1,512 if name=="PCM_Sink_CreateEx" else 128]
            if p["name"] == "srate": p["bounds"] = [1,4000000] if name=="PCM_Sink_CreateEx" else [1000,1536000]
            if p["name"] == "bpm": p["bounds"] = [1,2400]
            if p["name"] == "div": p.update(bounds=[-7679,32767],encoding="midi-division")
        detail="Accepts an installed encoder tag, a configuration read from its host dialog, or {nativeEncoderConfig:id} published by a native encoder extension."
        if name=="PCM_Sink_CreateEx":
            e["adapterRequires"].append("PCM_Sink_GetExtension")
            detail+=" Within a signed 32-bit byte rate, extended rates or more than 128 channels accept explicit WAVE, AIFF, CAF or WavPack, a matching {nativeEncoderProfile:id}, or an empty configuration when the host defaults to WAVE. An empty configuration uses the host encoder regardless of the filename suffix. Explicit FLAC supports 1–999 Hz with up to eight channels. FLAC, MP3 and Opus accept four-byte tags or complete settings from the host dialog in the same document for up to eight channels above 1.536 MHz through 4 MHz. The factory may return null. MP3 and Opus retain host resampling at these rates and at 1–999 Hz with up to eight requested channels. Write using the channel count reported by the encoder. A four-byte Vorbis tag or complete configuration accepts up to 255 channels through 4 MHz within the byte-rate limit. The encoder can return null at unsupported rates. A published profile matches the exact channel count, rate, and buildpeaks flag."
        if name in {"PCM_Sink_CreateMIDIFile","PCM_Sink_CreateMIDIFileEx"}:
            detail+=" Accepts positive PPQ or a sign-extended SMPTE division word."
        if name=="PCM_Sink_GetExtension":
            detail+=" Short configurations use the host default extension. An unknown four-byte tag returns an empty string."
        if name!="PCM_Sink_GetExtension": detail+=" The owned sink supports typed format, cue and source operations, DONE and SETQUANT. GIVE_TRACK_HINT requires a synchronous contract declared by the encoder for this exact sink instance. Release derived sources before DONE."
        return limit(detail,grant=1024,read=name=="PCM_Sink_GetExtension")
    if name == "SelectProjectInstance":
        e["adapterRequires"] = ["EnumProjects"]
        e["hostInteraction"] = True
        return limit("Accepts the current project, a live subproject handle, or {projectIndex:n} for an open project tab. A successful switch invalidates prior project handles. Subsequent calls in the same run see the selected project.",grant=1024,read=False)
    if name == "DeleteTrackMediaItem":
        e["hostInteraction"] = True
    if name == "GetSubProjectFromSource":
        e["sourceProject"] = True
        return limit("The returned project token is bound to the originating media source and can be passed to SelectProjectInstance.",grant=1024)
    if name in {"Audio_Init","Audio_Quit","midi_init","midi_reinit","reduce_open_files","get_config_var_string"}:
        if name in {"Audio_Init","Audio_Quit","midi_init","midi_reinit"}:
            e["hostInteraction"] = True
        if name == "reduce_open_files":
            ps[0]["bounds"] = [0,3]
        return limit("Requires explicit access to shared host configuration and devices.", grant=512, read=name=="get_config_var_string")
    if name in {"InsertMedia", "InsertMediaSection", "Main_openProject", "Main_SaveProject", "Main_SaveProjectEx",
                "OpenColorThemeFile", "RenderFileSection", "CalcMediaSrcLoudness"}:
        for p in ps:
            if p["type"] == "const char*":
                p["encoding"] = "app-path"
        if name == "RenderFileSection":
            ps[2]["bounds"] = ps[3]["bounds"] = [-0.5,1.5]
            ps[4]["bounds"] = [0.00125,512]
        e["hostInteraction"] = True
        if name == "Main_SaveProjectEx":
            return limit("Uses project I/O access. An optional fourth argument releases managed MIDI attachments with host UI access and can relocate WAVE, AIFF, FLAC, MP3 or Ogg Vorbis media, including single SECTION wrappers, with host file access. Moves can return a document-owned retry handle. Windows moves can opt in to releasing shared cached files with grant 512.", grant=1024, read=False)
        return limit("Uses project I/O access. Host file access also permits SDK paths and project prefixes. Project media references persist after the document closes.", grant=1024, read=False)
    if name.startswith("plugin_get") and name.endswith("FilterList"):
        e["returnEncoding"] = "filter-list"
        return limit("Copies the SDK double-NUL-terminated filter list into an array of strings.")
    if name in {"ValidatePtr", "ValidatePtr2"}:
        allowed = ["MediaTrack*", "MediaItem*", "MediaItem_Take*", "ReaProject*", "TrackEnvelope*", "PCM_source*"]
        ps[-2].update(encoding="typed-handle", typeArg=len(ps)-1, nullable=True)
        ps[-1]["values"] = allowed
        if name == "ValidatePtr2":
            ps[0]["nullable"] = True
        return limit("Accepts null or a document handle. Null, stale and wrong-type object handles return false.")
    if name in {"GetSetMediaItemInfo", "GetSetMediaItemTakeInfo", "GetSetMediaTrackInfo", "GetSetTrackSendInfo"}:
        ps[-1]["encoding"]="property-value"
        e.update(returnEncoding="property-value", adapterRequires=["guidToString","stringToGuid","ValidatePtr2",
                 "GetTrackGUID","GetSetMediaItemInfo_String","GetSetEnvelopeInfo_String"])
        return limit("SDK property declarations determine the value type. Pass null to read and a typed value with write access to set.")
    if name in {"GetTrackStateChunk", "GetItemStateChunk", "GetEnvelopeStateChunk"}:
        return limit("Reads a bounded project-state chunk for a validated object under the project-state grant.", grant=8)
    if name in {"GetSetTrackState", "GetSetTrackState2", "GetSetItemState", "GetSetItemState2", "GetSetEnvelopeState", "GetSetEnvelopeState2"}:
        ps[1].update(encoding="state-chunk",direction="inout",capacity=ps[2]["name"])
        ps[2]["capacityFor"]=1
        return limit("Pass null, empty text or a document buffer starting with NUL to read. A nonempty state chunk requires write and project I/O access.", grant=8)
    if name == "GetSetObjectState" or name == "GetSetObjectState2":
        ps[0].update(encoding="object-handle", allowedTypes=["MediaTrack*", "MediaItem*", "TrackEnvelope*"])
        ps[1]["encoding"] = "heap-query"
        e.update(returnEncoding="owned-text", adapterRequires=["FreeHeapPtr"])
        return limit("Empty text reads a chunk. Nonempty text writes with project I/O access. {owned:true} retains the returned allocation for FreeHeapPtr.", grant=8)
    if name.startswith("GetSet") and name.endswith("Info_String"):
        ps[-2].update(encoding="sdk-string", direction="inout")
        e.update(writeWhen=len(ps)-1, adapterRequires=["realloc_cmd_register_buf","realloc_cmd_clear"])
        return limit("The last argument selects read or write. Reads use a host-registered NeedBig buffer.", read=False)
    if name == "GetTrackMIDILyrics":
        e["adapterRequires"] = ["realloc_cmd_register_buf","realloc_cmd_clear"]
        return limit("The host can grow the initial lyric buffer. A document buffer retains its handle and receives the grown bytes within the document's shared buffer budget. Large lyrics return the handle instead of inline text.")
    if name == "GetSetTrackMIDISupportFile":
        ps[-1].update(encoding="optional-path", nullable=True)
        return limit("Pass null to query, or a filename with write and host file access to set it.")
    if name in {"file_exists", "EnumerateFiles", "EnumerateSubdirectories", "GetPeakFileName", "GetPeakFileNameEx", "GetPeakFileNameEx2", "relative_fn"}:
        ps[0]["encoding"] = "app-path"
        return limit("Supports entry-relative paths and, with host file access, native SDK paths.")
    if name in {"TrackFX_SetPreset", "TakeFX_SetPreset"}:
        ps[-1]["encoding"] = "preset-name"
        return limit("Selects an installed preset by name. Host file access also permits SDK preset paths.", read=False)
    if name == "LICE_LoadPNGFromResource":
        ps[0].update(encoding="resource-module",nullable=True)
        ps[1]["encoding"]="module-resource"
        ps[2]["nullable"]=True
        e["reuseBitmap"]=2
        return limit("Pass null for the host executable or {nativeModule:id} for a Windows module published by its owner. Accepts a resource name or numeric ID and an optional destination bitmap. The WDL loader returns null on non-Windows hosts.",grant=64)
    if name in {"ReaScriptError","SetRenderLastError"}:
        return limit("Writes the host's shared diagnostic text. ReaScriptError appends to the host script output and SetRenderLastError replaces the render error. Display and consumption depend on the host script or render context.",grant=2048,read=False)
    if name == "OpenMediaExplorer":
        ps[0]["encoding"] = "existing-app-file"
        e.update(returnEncoding="opened-window",windowRole=name,hostInteraction=True)
        return limit("Selects or plays an entry-local file or an authorized host path and returns success. Pass {file, returnWindow:true} for a borrowed Media Explorer window handle or null.", grant=1040, read=False)
    if name == "LICE__GetBits":
        e.update(returnEncoding="pixels", adapterRequires=["LICE__GetWidth", "LICE__GetHeight", "LICE__GetRowSpan", "LICE__IsFlipped"])
        return limit("Copies up to 8192 pixels. Pass 'view' for live visible rows or 'storage' for spans across the physical stride, including initialized padding. Storage changes invalidate either view.")
    if name in {"CalculatePeaks", "CalculatePeaksFloatSrcPtr", "HiresPeaksFromSource"}:
        for p in ps:
            if p["type"] == "PCM_source_transfer_t*": p["encoding"] = "audio-block"
            if p["type"] == "PCM_source_peaktransfer_t*": p.update(encoding="peak-block", direction="inout")
        detail = ("Reads a bounded peak block from a short WAV snapshot or an authorized host decoder source."
                  if name == "HiresPeaksFromSource"
                  else "Interleaved PCM and peak buffers use matching channels and time spans. Samples accept an array or {buffer, frames} within the allocated document buffer.")
        return limit(detail+" Peak blocks accept a sample-rate hint, optional minima and up to two managed peak extras.")
    if name in {"ReaperGetPitchShiftAPI", "Resampler_Create"}:
        if ps: ps[0]["constant"] = 20
        e["virtualDestructor"] = True
        detail=("GetBuffer prepares an input block with a document buffer. BufferDone commits the supplied frame count. Extended accepts the minimum and maximum product query, channel-limit and output tempo operations." if ps else
                "Extended accepts mode selection, feed direction, preallocation and fractional reset.")
        return limit("Returns an owned DSP interface with array or document buffer block processing and release on teardown. " + detail)
    if name == "joystick_enum":
        e["hostInteraction"] = True
    if name.startswith("joystick_") and name != "joystick_enum":
        if name in {"joystick_getaxis", "joystick_getpov"}:
            e["adapterRequires"] = ["joystick_getinfo"]
        if name == "joystick_getpov":
            return limit("Returns the SDK sentinel 655.35 for an unavailable POV index on a live document-owned device.", grant=32)
        return limit("Access requires the input-device grant and a document-owned joystick. Axis and POV indices are checked against the device.", grant=32)
    if name == "GetCurrentProjectInLoadSave":
        return limit("Returns a validated project handle when the host reports an active load or save context.")
    if name in {"SetThemeColor", "ThemeLayout_SetParameter", "ThemeLayout_SetLayout", "Dock_UpdateDockID"}:
        if name == "Dock_UpdateDockID":
            ps[0]["scope"] = "docker"
            ps[1]["bounds"] = [-1, 15]
            return limit("Pass an entry-local identifier or {id, scope:'host'} with shared state access.", grant=16, read=False)
        return limit("Requires explicit host UI settings and write grants.", grant=16, read=False)
    if name == "GetConfigWantsDock":
        ps[0]["scope"] = "docker"
        return limit("Reads an entry-local preference or {id, scope:'host'} with shared state access.")
    if name in {"DockWindowActivate", "DockWindowRefreshForHWND", "screenset_updateLastFocus"}:
        ps[0]["windowRole"] = "any"
        if name != "screenset_updateLastFocus":
            ps[0]["documentWindow"] = True
        if name == "DockWindowActivate":
            e["hostInteraction"] = True
        return limit("Accepts a live role-checked host window or 'self' for the standalone document window."
                     if name != "screenset_updateLastFocus" else "Accepts a live role-checked host window.", grant=16, read=False)
    if name in {"TrackFX_GetFloatingWindow", "TakeFX_GetFloatingWindow"}:
        e.update(windowRole=name, adapterRequires=[name, name.replace("FloatingWindow","FXGUID"), "guidToString"])
        return limit("Window validity is tied to its track or take, FX GUID, slot and current host window.")
    if name in {"resolve_fn", "resolve_fn2", "image_resolve_fn"}:
        ps[0]["encoding"] = "existing-app-file"
        if name == "resolve_fn2": ps[-1].update(encoding="search-subdir", nullable=True)
        if name == "image_resolve_fn":
            return limit("Without host file access, validates the full entry-local path before writing bounded output.")
        return limit("Without host file access, validates the full entry-local path before writing bounded output. Optional search directories require host file access.")
    if name in {"PCM_Source_CreateFromFile", "PCM_Source_CreateFromFileEx", "LICE_LoadPNG"}:
        ps[0]["encoding"] = "png-snapshot" if name == "LICE_LoadPNG" else "wav-snapshot"
        if name == "LICE_LoadPNG":
            ps[1]["nullable"]=True
            e["reuseBitmap"]=1
        detail = "Loads a validated entry-local snapshot, or a file through the host decoder with host file access. The document owns the result."
        if name!="LICE_LoadPNG": detail+=" The source supports typed metadata, cue and peak queries through method on supporting decoders."
        return limit(detail, grant=64)
    if name == "CalculateNormalization":
        ps[1]["bounds"] = [0,5]
        e["hostInteraction"] = True
        return limit("Accepts an owned WAV snapshot or immutable managed PCM decoder. Two zero bounds scan the entire source. Host file access also accepts validated host decoder sources.")
    if name == "SetMediaItemTake_Source":
        ps[1]["nullable"] = True
        e["adapterRequires"] = ["GetMediaItemTake_Source", "PCM_Source_Destroy","EnumProjects","CountMediaItems","GetMediaItem","CountTakes","GetTake"]
        return limit("Transfers an exclusive owned source. Host file access also allows replacement and copying of borrowed sources. Shared project sources remain live.", read=False)
    if name == "GetItemEditingTime2":
        ps[0].update(encoding="edit-source", direction="out", omitOutput=True)
        ps[1]["omitOutput"] = True
        e["adapterRequires"] = ["GetProjectStateChangeCount","ValidatePtr2"]
        return limit("Either output may be omitted. A returned source is bound to the current live edit and project revision.")
    if name in {"GetContextMenu","kbd_reprocessMenu"}:
        if name == "GetContextMenu":
            e["returnEncoding"] = "menu-role"
            ps[0]["bounds"] = [0,3]
        else: ps[0]["encoding"] = "menu-role"
        e["adapterRequires"] = ["GetContextMenu"]
        return limit("Only the four documented host menu roles can be retained and are re-resolved before use.", read=name == "GetContextMenu", grant=0 if name == "GetContextMenu" else 16)
    if name == "GetColorTheme":
        ps[0]["values"] = [-2,-1,0,1,2,4,5,6,24,25,28,29,35,36,37,38,40,61,*range(66,82),100,103,104]
        e["returnEncoding"] = "theme-color"
        return limit("Returns documented integer colors. Indices -1 and -2 return copied LOGFONT fields or the supplied fallback. SWELL requires a matching font in the current theme buffer.")
    if name == "AddExtensionsMainMenu":
        return limit("Requests the host's Extensions menu under the explicit UI and write grants.", grant=16, read=False)
    if name == "SendMIDIMessageToHardware":
        e["adapterRequires"] = ["GetNumMIDIOutputs"]
        return limit("Sends notes to an enumerated hardware output. Full MIDI packets additionally require the MIDI message grant.", grant=128, read=False)
    if name == "StuffMIDIMessage":
        return limit("Virtual keyboard notes use write access. Full messages require the MIDI message grant, control dispatch requires actions, and hardware ports require device output access.", read=False)
    return False



def classify(e):
    name, args, ret = e["name"], e["parameters"], e["returnType"]
    registrations = {
        "Audio_RegHardwareHook": (512,"Install 'stats' or a published realtime C++ hook with {nativeAudioHook:id}. Pass false and the registration handle to remove it. The statistics hook supports read(handle)."),
        "CreateLocalOscHandler": (256,"Pass null and 'queue' to collect packets, or null and {nativeOscReceiver:id} for a published C++ receiver and its userdata."),
        "SendLocalOscMessage": (256,"Sends a validated OSC packet from inline bytes, a UTF-8 string with NUL delimiters, or a managed {buffer,offset} range. With {mode:'immediateBundle',data}, validates the entire immediate bundle and sends its messages in packet order within the task SDK call budget. The default raw mode passes the complete packet and its timetags to the host in one call. Nesting is bounded by packet size (up to 16 MiB). Length is in bytes."),
        "DestroyLocalOscHandler": (256,"Closes a locally owned OSC registration."),
        "screenset_registerNew": (16,"Registers 'state' with initial bytes or {nativeScreenset:id} with null userdata. The published C++ callback supplies its own userdata."),
        "screenset_unregister": (16,"Removes this document's screenset registration by its local name."),
        "screenset_unregisterByParam": (16,"Removes this document's screenset registration by its opaque registration handle."),
        "PromptForAction": (16,"Opens, polls and closes a document-owned action-selection session. Teardown closes the session."),
        "plugin_register": (256,"Supports command IDs, managed control surfaces, published API_ exports, gaccel variants and published native callbacks, including the two-argument hwnd_info ABI. With host file access, file_in_project_ex accepts {path,project} and returns the SDK status and an owned registration. Remove registrations by their owned handles."),
    }
    for key in ("DockWindowAdd", "DockWindowAddEx", "DockWindowRemove"):
        registrations[key] = (16,"Pass 'self' for the document window or {nativeWindow:id} for a dockable window published by its native owner. Custom identifiers may use {id, scope:'host'} with shared state access.")
    registrations.update({
        "LICE__SetFromHFont": (0,"With UI access, use {nativeFont:id} for a copy (retained on SWELL), {borrowNativeFont:id} for a borrow, or {takeNativeFont:id} and ownership flag 512 for a one-time transfer."),
        "kbd_getCommandName": (0,"Returns the first assigned shortcut in out.s, or an empty string. Uses GetActionShortcutDesc with an explicit capacity."),
        "AddCustomizableMenu": (16,"Installs a menu in the main or a named host action section. Strings use the entry namespace and a 64-menu budget. {id, scope:'host'} preserves the SDK identifier and requires shared state access.")
    })
    for key in ("realloc_cmd_register_buf","realloc_cmd_ptr","realloc_cmd_clear"):
        registrations[key] = (0,"Registration accepts null, inline bytes or a {buffer,offset} range. Wrap the value in {scope:'sdk',data} for SDK resize behavior and document-local stack clearing. Native registrations remain synchronous.")
    registrations["GetColorThemeStruct"] = (0,"Copies enumerable integer colors and the native structure size. Pass 'fonts' for verified font records, 'fields' for named structure fields or {indices} for a checked batch of scalar slots.")
    for key in ("GetIconThemePointer","GetIconThemePointerForDPI"):
        hint = "Queries named theme icons or verified button states. Use {name,mode:'bitmap'} for an owned icon or background image, 'skin' for metadata or 'skinPreview' for sampled pixels. Pass {name,mode:'background'} to include verified background margins and alpha flags."
        if key == "GetIconThemePointerForDPI":
            hint += " Scale is a signed SDK integer, with 256 representing 1:1."
        registrations[key] = (0, hint)
    registrations["GetIconThemeStruct"] = (0,"Copies verified icon metadata and returns the SDK byte size. Pass 'buttons', 'skins' or {button,state,mode:'skinPreview'}. Pass {name,mode:'bitmap'} for an owned icon or background image. Pass {background:name} to include verified background margins and alpha flags.")
    registrations["screenset_register"] = (16,"Uses the typed screenset_registerNew callback ABI for managed state or published {nativeScreenset:id} callbacks.")
    registrations["LICE__GetDC"] = (0,"Returns a borrowed drawing target for a system bitmap with a device context. Use it with LICE bitmap operations. The context and bitmap are revalidated on every use.")
    registrations["PCM_Sink_ShowConfig"] = (80,"Pass an installed encoder's four-byte tag or configuration read from its host dialog, the exact byte count and 'self' or a verified host window handle. read(handle) copies the configuration and release(handle) closes the owned child dialog.")
    registrations.update({
        "ExecProcess": (272,"Confirms the supplied SDK command line in REAPER and forwards the timeout unchanged."),
        "AddRemoveReaScript": (272,"Confirms the script path in REAPER and forwards the SDK add, section and commit arguments."),
        "DuplicateCustomizableMenu": (16,"Copies a live source menu into a new or document-owned popup. Pass null to create the destination and use out.destmenu. release(handle) destroys the owned popup."),
        "get_midi_config_var": (512,"The deprecated 7.86 host returns null and size zero. Future nonempty untyped results are rejected without dereferencing host memory."),
        "GetPeaksBitmap": (0,"Renders peaks, waveforms or mono MIDI note and drum data with optional minima. MIDI accepts arrays or a live source queried immediately before drawing. The owned bitmap is up to 1024 by 1024 with width at most the peak point count."),
        "kbd_formatKeyName": (0,"Formats a validated ACCEL {fVirt,key} into a local SDK key-name buffer and returns out.s.")
    })
    previews = {"PlayPreview","PlayPreviewEx","PlayTrackPreview","PlayTrackPreview2","PlayTrackPreview2Ex",
                "StartPreviewFade","StopPreview","StopTrackPreview","StopTrackPreview2"}
    if name in previews:
        e.update(reason=None,write=True,run=True,registration=True,extraGrant=64,
                 constraint="Play accepts {source,track?,volume?,loop?,position?,outputChannel?} with an owned PCM source or an authorized copy of a file-backed WAVE, AIFF, FLAC, MP3 or Ogg Vorbis source. Output previews accept the SDK channel and mono flag. Track previews accept a track index or -1 with a validated track handle. Use out.preview for read, synchronized Update, fade or stop.",
                 requires=["StopPreview","StopTrackPreview2","ValidatePtr2"])
        if name == "PlayTrackPreview2Ex":
            e["constraint"] += " Accepts an independent copy of an in-project MIDI take source and signed volume from -64 to 64. Use midiTempo for a fixed BPM. With host file access, supported borrowed audio decoders include Opus and WavPack and may have up to 22 SECTION wrappers. WAVE, Opus and WavPack support 23 on macOS and Linux. REX files with up to one SECTION layer require an independent copy with the same path, decoder, channel count and sample rate. Also accepts a file-backed VIDEO source with up to sixteen SECTION layers when both decoders have matching audio stream classifications, channel counts and positive sample rates. Use negative measure_align for immediate playback or pass a nonnegative value up to 1048576.5. Pass null for the hosting project, or an inactive project with a numeric outputChannel under host file access."
        if name.startswith("Play"):
            next(p for p in args if p["name"]=="preview")["direction"]="inout"
        return
    if name in registrations:
        grant,detail=registrations[name]
        deps = (["DestroyLocalOscHandler"] if name=="CreateLocalOscHandler" else
                ["screenset_unregisterByParam"] if name=="screenset_registerNew" else [])
        e.update(reason=None,write=True,run=True,registration=True,extraGrant=grant,constraint=detail,requires=deps)
        if name in {"AddRemoveReaScript","ExecProcess"}:
            e.update(hostInteraction=True,requires=["ShowMessageBox"])
        if name=="DuplicateCustomizableMenu":
            e["requires"]=["GetContextMenu"]
            args[1]["direction"]="inout"
        if name=="get_midi_config_var":
            e.update(write=False)
            args[1]["direction"]="out"
        if name=="GetPeaksBitmap":
            e.update(write=False,requires=["LICE_CreateBitmap","LICE__Destroy","LICE__GetWidth","LICE__GetHeight"])
        if name=="kbd_formatKeyName":
            e.update(write=False)
            args[1]["direction"]="out"
        if name=="PCM_Sink_ShowConfig": e.update(requires=["PCM_Sink_Enum"],hostInteraction=True)
        if name in {"DockWindowAdd","DockWindowAddEx","DockWindowRemove","PromptForAction"}: e["hostInteraction"]=True
        if name=="LICE__GetDC": e.update(write=False)
        if name=="screenset_register": e["requires"]=["screenset_registerNew","screenset_unregisterByParam"]
        if name.startswith("realloc_cmd_"):
            e.update(write=False,requires=["realloc_cmd_register_buf","realloc_cmd_clear","realloc_cmd_ptr"])
        if name.startswith("GetIconTheme"):
            e.update(write=False,requires=["GetIconThemeStruct","LICE__GetWidth","LICE__GetHeight","LICE_GetPixel"])
            if name=="GetIconThemeStruct": args[0]["direction"]="out"
        if name=="GetColorThemeStruct":
            e.update(write=False,requires=["EnumThemeColors","GetThemeColor"])
            args[0]["direction"]="out"
        if name=="kbd_getCommandName":
            e.update(write=False,requires=["GetActionShortcutDesc","SectionFromUniqueID"])
            args[1]["direction"]="out"
        if name in {"Audio_RegHardwareHook","screenset_registerNew","screenset_register"}: args[-1]["direction"]="inout"
        return
    def exclude(code, detail):
        e.update(reason=code, exclusionDetail=f"{name}: {detail}")
    constrained = constrained_contract(e)
    for pattern, code, detail in RESTRICTIONS:
        if not constrained and re.fullmatch(pattern, name, re.I):
            return exclude(code, detail)
    types = [ret, *(p["type"] for p in args)]
    deps = {IDENTITY[t] for t in types if t in IDENTITY}
    if deps:
        deps.add("ValidatePtr2")
    if "ProjectMarker*" in types:
        deps.add("GetRegionOrMarker")
    deps.update(OWNERS[t] for t in types if t in OWNERS)
    if "GUID*" in types or "const GUID*" in types:
        deps.update({"stringToGuid", "guidToString"})
    if "PCM_source*" in types:
        deps.update({"GetProjectStateChangeCount", "GetMediaItemTake_Source", "GetMediaSourceParent"})
    if "KbdSectionInfo*" in types:
        deps.add("SectionFromUniqueID")
    if ret == "PCM_source*" and name in {"GetMediaItemTake_Source", "GetMediaSourceParent"}:
        e["borrowedFrom"] = 0
    elif ret in OWNERS:
        e["release"] = OWNERS[ret]
    if name in OWNERS.values():
        e["destroy"] = True
    windows = {"GetMainHwnd", "MIDIEditor_GetActive", "GetTooltipWindow", "Splash_GetWnd"}
    if name in windows:
        e["windowRole"] = name
        deps.add(name)
        if name == "MIDIEditor_GetActive":
            deps.update({"MIDIEditor_GetTake", "ValidatePtr2", IDENTITY["MediaItem_Take*"]})
    returns = NUMBERS | OBJECTS | {"void", "const char*", "GUID*"}
    if name in windows:
        returns.add("HWND")
    if "windowRole" in e: returns.add("HWND")
    if not (e.get("returnEncoding") or e.get("virtualDestructor")) and ret not in returns:
        return exclude("NATIVE_RETURN", f"Return {ret}. " + type_risk(ret))
    for i, p in enumerate(args):
        typ, key = p["type"], p["name"]
        nxt = args[i + 1] if i + 1 < len(args) else {}
        if "capacityFor" in p or "fixedCapacity" in p or p.get("optionalWriteback") or p.get("encoding") in {"typed-handle", "object-handle", "null", "input-text", "sdk-string", "midi-delay", "state-chunk", "property-value", "peak-block", "audio-block", "edit-source", "menu-role", "midi-event", "size-t", "bitmap-background", "keyboard-message", "pcm-decoder", "pcm-decoder-filename", "resource-module"} or "windowRole" in p:
            continue
        if typ == "IReaperControlSurface*" and key == "ignoresurf":
            p.update(nullable=True, encoding="owned-control-surface")
            e["constraint"] = "Pass null, a document-owned handle, or {nativeSurface:id} for a control surface published by its native owner. Published surfaces require host action access."
            continue
        if typ == "INT_PTR" and name == "GetTrackInfo":
            p["encoding"] = "track-or-index"
            deps.update({"GetTrack", "GetMasterTrack", "ValidatePtr2", "GetTrackGUID"})
            continue
        if key == "fxname" and name.endswith(("FX_AddByName", "FX_GetByName")):
            p["encoding"] = "installed-fx"
        if typ == "HWND" and (name.startswith("MIDIEditor_") or name in {"IsWindowTextField", "DockIsChildOfDock"}):
            p["windowRole"] = "MIDIEditor_GetActive" if name.startswith("MIDIEditor_") else "any"
            if name in {"MIDIEditor_GetMode", "MIDIEditor_GetTake"}:
                p["nullable"] = True
            continue
        if name.endswith("ExtState") and key in {"section", "extname"}:
            p["scope"] = "entry"
        if name.endswith("ExtState") and key == "key":
            p["encoding"] = "key"
        if name == "AdvancePlaybackPosition":
            if key in {"npos", "loopcnt", "max_spls", "sflags"}:
                p["direction"] = "inout"
                continue
        if typ in {"RECT*", "const RECT*"}:
            direction = ("out" if typ == "RECT*" else "in") if name == "my_getViewport" else "inout"
            p.update(direction=direction, encoding="rect")
            if typ == "const RECT*" and name == "my_getViewport":
                p.update(nullable=True, fullWindowsCoordinates=True)
            if name == "EnsureNotCompletelyOffscreen":
                p["fullWindowsCoordinates"] = True
                e["constraint"] = "Accepts signed SDK coordinates for saved rectangles with representable extents."
            continue
        if name.startswith("LICE_"):
            if name == "LICE_ClipLine" and typ == "int":
                e["constraint"] = "Accepts signed SDK coordinates when the host clipping arithmetic is representable."
                continue
            if name == "LICE_Blit":
                e["constraint"] = "Unscaled bitmaps accept signed integer geometry and are clipped before calling the SDK. Scaled geometry keeps its bounded range."
                if typ == "LICE_IBitmap*":
                    p["nullable"] = True
                if key in {"dstx","dsty","srcx","srcy","srcw","srch"}:
                    continue
            if name == "LICE_Blur":
                e["constraint"] = "Accepts signed SDK geometry. Clips to the source and destination before calling the host. Null bitmaps and clipped regions smaller than 2 by 2 leave pixels unchanged."
                if typ == "LICE_IBitmap*":
                    p["nullable"] = True
                if typ == "int":
                    continue
            if name in {"LICE_BorderedRect", "LICE_DrawRect", "LICE_FillRect"} and key in {"x", "y", "w", "h"}:
                continue
            if name == "LICE_RotatedBlit" and key in {"dstw", "dsth", "srcw", "srch"}:
                p["bounds"] = [-1024, 1024]
                continue
            if name in {"LICE_FillRect", "LICE__DrawText"} and typ == "LICE_IBitmap*":
                p["nullable"] = True
            if name == "LICE_CombinePixels" and key == "alpha":
                e["constraint"] = "Additive blend mode accepts signed alpha when the SDK fixed-point arithmetic fits. Other modes accept alpha from 0 to 1."
                continue
            if name in {"LICE_SimpleFill", "LICE_ClearRect", "LICE_MultiplyAddRect"}:
                if typ == "LICE_IBitmap*":
                    p["nullable"] = True
                if key in {"x", "y", "w", "h"}:
                    continue
                if name == "LICE_MultiplyAddRect" and key.endswith(("sc", "add")):
                    e["constraint"] = "Coefficients must keep WDL fixed-point conversion, multiplication and addition in signed int range."
                    continue
            if name in {"LICE_GetPixel", "LICE_PutPixel"}:
                if key in {"x", "y"}:
                    continue
                if typ == "LICE_IBitmap*":
                    p["nullable"] = True
                    deps.update({"LICE__GetWidth", "LICE__GetHeight"})
            if name == "LICE_FillConvexPolygon" and key in {"x", "y"}:
                p.update(encoding="coordinates", count=3, documentBuffer=True)
                continue
            if name in {"LICE_CreateBitmap", "LICE__resize"} and key in {"w", "h"}:
                p["bounds"] = [-2147483648, 67108864]
                continue
            if typ == "LICE_pixel_chan*":
                p["encoding"] = "glyph"
                continue
            if key == "mode" and name not in {"LICE_CreateBitmap", "LICE_FillConvexPolygon", "LICE_ScaledBlit", "LICE_ThickFLine"}:
                # WDL uses the low byte for the operation and higher bits for blit flags.
                modes = (*range(6), *range(0xf0,0x100)) if name == "LICE_Blit" else range(6)
                p["values"] = sorted(mode | flags for mode in modes for flags in
                                     (0, 0x100, 0x10000, 0x10100, 0x20000, 0x20100, 0x30000, 0x30100))
                continue
            if typ in {"int", "float", "double"}:
                if name=="LICE_FillConvexPolygon" and key=="npoints":
                    p["bounds"]=[-2147483648,2097152]
                    continue
                if ((name=="LICE_ScaledBlit" and key in {"dstx","dsty","dstw","dsth","srcx","srcy","srcw","srch","alpha","mode"})
                    or (name=="LICE_FillConvexPolygon" and key in {"alpha","mode"})
                    or (name=="LICE_ThickFLine" and key in {"alpha","mode"})):
                    continue
                if name=="LICE_ThickFLine" and key in {"x1","y1","x2","y2","wid"}:
                    if key!="wid": p["encoding"]="coordinate-double"
                    continue
                wide_geometry = name in {
                    "LICE_CreateBitmap", "LICE__resize", "LICE_GetPixel", "LICE_PutPixel", "LICE_FillRect", "LICE_Blit",
                    "LICE_DrawRect", "LICE_Line", "LICE_LineInt", "LICE_RotatedBlit", "LICE_ClipLine",
                    "LICE_DrawChar", "LICE_FillCircle", "LICE_RoundRect", "LICE_Circle", "LICE_Arc", "LICE_DrawGlyph",
                    "LICE_DrawCBezier", "LICE_FillCBezier", "LICE_FillTriangle", "LICE_FillTrapezoid", "LICE_DrawText",
                }
                extent = 1024 if wide_geometry and key not in {"angle", "minAngle", "maxAngle"} else 512
                if name=="LICE_GradRect" and key in {"dstx", "dsty", "dstw", "dsth"}:
                    extent = 1024
                p["bounds"] = ([1, extent]
                               if key in {"w", "h", "srcw", "srch", "dstw", "dsth", "glyph_w", "glyph_h", "wid"}
                               else [3, 64] if key == "npoints" else [0.1, 16] if key == "tol"
                               else [0, 1] if key == "alpha" else [0, 1] if name == "LICE_CreateBitmap" and key == "mode"
                               else [0, extent] if key in {"r", "cornerradius"} else [-extent, extent])
        if typ in OBJECTS | NUMBERS:
            continue
        if typ in {"const char*", "char*"}:
            sized = nxt.get("name") == key + "_sz" and nxt["type"] in {"int", "int*"}
            binary = name.startswith("MIDI_") and ("msg" in key.lower() or "bytestr" in key or key.startswith("buf"))
            if typ == "const char*" and not sized:
                continue
            p["direction"] = "in" if typ.startswith("const") else "out"
            p["encoding"] = "bytes" if binary or typ.startswith("const") else "utf8"
            if sized:
                p["capacity"] = nxt["name"]
                nxt["capacityFor"] = i
                if binary:
                    p["documentBuffer"] = True
                if nxt["type"] == "int*":
                    nxt["direction"] = "inout"
                    if binary:
                        nxt["documentBuffer"] = True
            elif name in {"GetSetMediaItemInfo_String", "GetSetMediaItemTakeInfo_String", "GetSetMediaTrackInfo_String",
                          "GetSetEnvelopeInfo_String", "GetSetRegionOrMarkerInfo_String"}:
                args[i-1]["values"] = ["GUID"]
                args[i+1]["constant"] = False
                p["fixedCapacity"] = 64
            elif fixed := re.search(r"Need(64|128)$", key):
                p["fixedCapacity"] = int(fixed[1])
            else:
                return exclude("UNBOUNDED_BUFFER", f"{key} ({typ}) has no byte capacity in the SDK contract.")
            if name in {"GetSetProjectNotes", "GetSetProjectAuthor", "TimeMap_GetMetronomePattern", "GetUserInputs"}:
                p["direction"] = "inout"
            continue
        if typ == "const char**" and "out" in key.lower():
            p["direction"] = "out"
            continue
        if typ in {"GUID*", "const GUID*"}:
            p["direction"] = "out" if name in {"genGuid", "stringToGuid"} else "in"
            continue
        if typ == "MediaItem_Take**" and "Out" in key:
            p["direction"] = "out"
            deps.update({"ValidatePtr2", IDENTITY["MediaItem_Take*"]})
            continue
        if typ.rstrip("*").removeprefix("const ") not in NUMBERS or not typ.endswith("*"):
            return exclude("NATIVE_PARAMETER", f"{key} ({typ}). " + type_risk(typ))
        if name in {"GetAudioAccessorSamples", "GetMediaItemTake_Peaks", "PCM_Source_GetPeaks"} and typ == "double*":
            p.update(direction="out", encoding="samples")
        elif "InOut" in key or name in {"LICE_ClipLine", "GetSet_LoopTimeRange", "GetSet_LoopTimeRange2"}:
            p["direction"] = "inout"
        elif "InOptional" in key or typ.startswith("const "):
            p["direction"] = "in"
        elif "out" in key.lower() or name.startswith("GetPreferredDisk") or name in {"GetPlayLoopCnt", "GetTrackInfo", "LICE_MeasureText"}:
            p["direction"] = "out"
            if name == "GetPreferredDiskWriteMode" and key == "nb":
                p["secondOutput"] = "nbMax"
                e["constraint"] = "Returns the SDK's initial and maximum write buffer counts in out.nb and out.nbMax."
        else:
            return exclude("POINTER_EXTENT", f"{key} ({typ}) has no scalar direction or bounded array extent in the declaration.")
    if name == "TimeMap_GetMetronomePattern":
        args[2]["writePrefix"] = "SET:"
        e["constraint"] = "Reads a plain or EXTENDED metronome pattern. SET: requires write access and a pattern matching the time signature. A-D and . count as one beat each. A group of three clicks in parentheses counts as two beats."
        deps.add("TimeMap_GetTimeSigAtTime")
    if name == "ResolveRenderPattern":
        args[1]["nullable"] = True
        args[3].update(encoding="string-list", nullable=True)
    if name == "EnumProjects":
        args[1]["nullable"] = True
        deps.update({"GetMasterTrack","GetTrackGUID","ValidatePtr2"})
    if name == "MIDI_GetTextSysexEvt":
        args[6].update(nullable=True, nullableCapacity=True)
        args[7]["nullable"] = True
    if name == "GetRegionOrMarker":
        args[2]["nullable"] = True
    if name == "GetTakeMarker":
        args[2]["nullable"] = True
    if name == "GetTrackMIDILyrics":
        args[2]["documentText"] = True
        args[3]["textCapacity"] = True
    if name in {"GetSetProjectNotes", "GetTrackName", "GetTrackSendName", "GetTrackReceiveName", "GetUserInputs"}:
        args[-2]["documentText"] = True
        args[-1]["textCapacity"] = True
    if name == "GetArmedCommand":
        args[0]["nullable"] = True
    if name in {"GetTrackName", "GetTrackSendName", "GetTrackReceiveName"}:
        args[-2]["nullable"] = True
    if name == "GetDisplayedMediaItemColor2":
        args[1]["nullable"] = True
    if name == "GetEnvelopeInfo_Value":
        args[1].update(encoding="numeric-property", handleProperties={
            "P_TRACK": "MediaTrack*", "P_DESTTRACK": "MediaTrack*",
            "P_ITEM": "MediaItem*", "P_TAKE": "MediaItem_Take*",
        })
        e["constraint"] = "Documented object properties return a typed document handle or null. Numeric properties return numbers."
    if name.endswith("Info_Value") and ("Media" in name or "TrackSend" in name):
        # Never expose the SDK's numeric encoding of a native address.
        for p in args:
            if p["type"] == "const char*": p["encoding"] = "numeric-property"
        readers = {
            "GetMediaItemInfo_Value": ("GetSetMediaItemInfo", ["P_TRACK"]),
            "GetMediaItemTakeInfo_Value": ("GetSetMediaItemTakeInfo", ["P_TRACK", "P_ITEM", "P_SOURCE"]),
            "GetMediaTrackInfo_Value": ("GetSetMediaTrackInfo", ["P_PARTRACK", "P_PROJECT", "P_ENV:"]),
            "GetTrackSendInfo_Value": ("GetSetTrackSendInfo", ["P_DESTTRACK", "P_SRCTRACK", "P_ENV:"]),
        }
        if name in readers:
            reader, properties = readers[name]
            e.update(pointerPropertyReader=reader, pointerProperties=properties,
                     constraint="Documented object properties return a typed document handle or null. Numeric properties return numbers.")
    for p in args:
        if p["type"] in OBJECTS and p["name"].endswith("InOptional"):
            p["nullable"] = True
        if p["type"] == "ReaProject*":
            if p["name"] == "projOptional":
                p["nullable"] = True
            if name in {"GetProjectName", "GetProjectPathEx", "GetProjExtState", "SetProjExtState", "GetSetProjectAuthor"}:
                p["inactiveProject"] = True
                e["constraint"] = "An explicit handle can address an open inactive project with host file access."
            if name in {"AnyTrackSolo", "CountMediaItems", "CountProjectMarkers", "CountSelectedMediaItems",
                        "CountSelectedTracks", "CountSelectedTracks2", "CountTempoTimeSigMarkers",
                        "EnumProjectMarkers2", "EnumProjectMarkers3"}:
                p["inactiveProject"] = True
                e["constraint"] = "With host file access, an explicit project handle can query an open inactive tab."
            if name in {"TimeMap2_GetDividedBpmAtTime", "TimeMap2_GetNextChangeTime", "TimeMap2_QNToTime",
                        "TimeMap2_timeToQN", "TimeMap_curFrameRate", "TimeMap_GetMeasureInfo",
                        "TimeMap_GetTimeSigAtTime", "TimeMap_QNToTime_abs", "TimeMap_timeToQN_abs",
                        "Undo_CanRedo2", "Undo_CanUndo2", "Undo_GetCurEntry", "Undo_GetEntryDesc",
                        "Undo_GetEntryTime", "Undo_GetNumEntries", "Undo_IsEntryAltTree"}:
                p["inactiveProject"] = True
                e["constraint"] = (e.get("constraint", "") +
                                   " An open inactive tab can be queried with host file access.").strip()
        if p["direction"] == "out" and name in {
                "CountProjectMarkers", "EnumProjectMarkers", "EnumProjectMarkers2", "EnumProjectMarkers3",
                "Envelope_Evaluate", "Envelope_GetParentTrack", "Envelope_GetParentTake",
                "GetEnvelopePoint", "GetEnvelopePointEx", "GetLastMarkerAndCurRegion", "GetMediaSourceLength",
                "GetPlayLoopCnt", "GetTrackInfo",
                "GetTCPFXParm", "GetTempoTimeSigMarker", "GetTrackState", "GetTrackUIPan", "GetTrackUIVolPan",
                "GetTrackSendUIVolPan", "GetTrackReceiveUIVolPan",
                "MIDI_CountEvts", "MIDI_GetCC", "MIDI_GetCCShape", "MIDI_GetNote",
                "TakeFX_GetIOSize", "TakeFX_GetParam", "TakeFX_GetParamEx", "TakeFX_GetParameterStepSizes",
                "TakeFX_GetPinMappings", "TakeFX_GetPresetIndex", "TrackFX_GetEQParam", "TrackFX_GetIOSize",
                "TrackFX_GetParam", "TrackFX_GetParamEx", "TrackFX_GetParameterStepSizes", "TrackFX_GetPinMappings",
                "TrackFX_GetPresetIndex", "TimeMap_curFrameRate", "TimeMap_GetMeasureInfo", "TimeMap_GetTimeSigAtTime",
                "MediaExplorerGetLastPlayedFileInfo"}:
            p["omitOutput"] = True
        if p["direction"] == "out" and p["name"].endswith("OutOptional"):
            if p["type"] == "char*" and p.get("capacity"):
                p["nullable"] = True
            elif p["type"] in {"int*", "bool*", "double*", "const char**", "MediaItem_Take**"}:
                p["omitOutput"] = True
    if name == "GetTakeStretchMarker":
        for p in args[2:]:
            p.update(direction="inout", zeroOnNull=True)
        e["constraint"] = ("For idx = -1, pass the item position, or -1 and the source position, to find the next marker. "
                           "Null initializes either position to zero. Use {omit:true} to omit the source position output.")
    if name == "MIDI_SetAllEvts":
        args[1]["encoding"] = "bytes-or-document-buffer"
        e["constraint"] = "Accepts a validated packed MIDI byte array (up to 64 KiB) or a complete record prefix within an allocated document buffer."
    elif any(p.get("encoding") == "bytes" and p.get("documentBuffer") for p in args):
        e["constraint"] = "Accepts an inline byte array or output placeholder up to 64 KiB, or a byte range within an allocated document buffer. A successful read writes only the returned byte prefix."
    if name == "MIDI_eventlist_Create":
        e["constraint"] = "Creates an owned MIDI event list. ReadRange copies bounded pages from an SDK byte cursor."
    if name in {"GetAudioAccessorSamples", "GetMediaItemTake_Peaks", "PCM_Source_GetPeaks"}:
        e["constraint"] = "Pass null for up to 8192 inline values or provide a document buffer whose allocated extent covers the SDK output. Read ranges with ReadDoubles."
    if name == "AdvancePlaybackPosition":
        e["constraint"] = "Accepts a positive sample rate and SDK frame count. The predicted interval must fit in a signed SDK sample count."
    if name == "GetSetProjectNotes":
        e["constraint"] = "Read mode uses the supplied byte capacity. Write mode ignores it and accepts inline text or a NUL-terminated document buffer. Large results return the supplied handle."
    if name in {"LICE_CreateBitmap","LICE__resize"}:
        e["constraint"] = "Accounts for retained bitmap storage under a shared 64 MiB budget, or 256 MiB with host configuration access."
    if name == "LICE_FillConvexPolygon":
        args[0]["nullable"] = True
        e["constraint"] = "Pass matching signed SDK coordinate arrays or document buffers. The bridge checks buffer extents and its document allocation limit. The SDK handles scaling, edge selection, clipping and blending. Counts below three have no effect."
    if name == "LICE_ScaledBlit":
        args[0]["nullable"] = args[1]["nullable"] = True
        deps.update({"LICE__GetWidth", "LICE__GetHeight", "LICE__GetRowSpan", "LICE__IsFlipped"})
        e["constraint"] = "Supports signed destination extents and fractional source geometry. Near-limit reverse sampling can use multiple samples if every sample stays in storage and the final 16.16 cursor fits. Null bitmaps, zero destination extents, and rectangles outside the destination leave pixels unchanged. Physical edge contact without pixel overlap also leaves pixels unchanged. Uses WDL's fixed-point blend ranges. For copy, add and dodge on nonoverlapping bitmaps, including mixed unscaled software and owned system bitmaps with valid physical pixel extents, source alpha can permit wider gain with nearest or bilinear sampling. Forwards mode flags and reserved blend operations to the SDK. Channel copies can use different scales within pixel storage. The integer channel-copy path treats finite alpha as a zero/nonzero switch. Noninteger channel geometry follows the host resampler."
    if name == "LICE_ThickFLine":
        args[0]["nullable"] = True
        e["constraint"] = "Accepts SDK mode integers. Unknown blends leave the Windows software bitmap unchanged. One-pixel endpoints can use SDK integer clipping. Axis-aligned copy and low-channel additive strokes can use wider gains when actual products fit. Clipped copies on unscaled software bitmaps and owned top-down system bitmaps (including scaled bitmaps) can retain visible antialiased edges. Expanded work is limited to 33,554,432 for opaque axis-aligned copy and 20,971,520 for other expanded strokes. Diagonal and axis-aligned strokes in modes 0–5 accept quantized gains from 1/256 to 1. The bitmap budget still applies. Diagonal work counts visible pixels and spans. Fixed-point and storage checks still apply."
    e.update(reason=None, write=(not READ.match(name) or name in MUTATING_GET) and not (name.startswith("LICE_") or name in windows or name.startswith(("MIDIEditor_Get", "MIDIEditor_Enum")) or name == "DockIsChildOfDock" or e.get("destroy") or "release" in e or any("constant" in p for p in args) or name in {"AdvancePlaybackPosition", "EnsureNotCompletelyOffscreen", "my_getViewport", "SectionFromUniqueID", "kbd_enumerateActions", "kbd_getTextFromCmd", "get_ini_file", "joystick_enum"}), run=True, requires=sorted(deps))

    if constrained:
        e["write"] = not e.pop("restrictedRead")
        e["requires"] = sorted(set(e["requires"]) | set(e.pop("adapterRequires", [])))
        return
    mode = next((i for i,p in enumerate(args) if p["type"] == "bool" and p["name"] in
                 {"is_set", "isSet", "set", "create", "instantiate", "clear"}), None)
    if e["write"] and mode is not None and (name.startswith("GetSet") or name in MUTATING_GET or name == "MIDIEditorFlagsForTrack"):
        e["writeWhen"] = mode

def type_risk(typ):
    return TYPE_RISKS.get(typ, f"The SDK requires a native {typ} with externally managed storage or platform-specific lifetime.")

