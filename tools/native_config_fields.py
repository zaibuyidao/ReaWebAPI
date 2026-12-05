"""Typed storage copied by get_config_var after the host validates its extent."""

# The Windows SDK audit checks these declarations against live REAPER storage.
# Project fields must also match projectconfig_var_addr for the active project.
CONFIG_FIELD_GROUPS = (
    ('bytes', 16, False, """
        midiins midiins_all midiins_cs midiins_nowarn midiouts midiouts_clock midiouts_clock_nospp
        midiouts_llmode midiouts_noreset midiouts_nowarn
    """),
    ('bytes', 128, False, "ide_colors"),
    ('bytes', 520, False, "midiinflags"),
    ('bytes-variable', 65536, False, "afxcfg bouncecfg reccfg rendercfg rendercfg2"),
    ('counter', 0, False, """
        __reascript_runcnt
    """),
    ('f32', 4, False, """
        env_pt_scale env_pt_scale2 fontscaling pdcautobypassms specedit_compratio specedit_compthresh
        specedit_fadehi specedit_fadein specedit_fadelow specedit_fadeout specedit_gain
        specedit_gatefloor specedit_gatethresh stretchmarkerfade uiscale
    """),
    ('f32', 4, True, """
        vzoom3
    """),
    ('f64', 8, False, """
        automuteval autoreturntime autoreturntime_action customfadecurve customfadecurve2
        customxfadecurve customxfadecurve2 deffadecurve deffadecurve2 deffadelen defhwvol defsendvol
        defsplitxfadelen deftrackvol defxfadecurve defxfadecurve2 envtranstime envvzoomscale fxenvinterp
        maxplayoffsrate maxspeakgain maxvzoom multitouch_rotate_gear multitouch_swipe_gear
        multitouch_zoom_gear pooledenvtranstime popclickfloor popclickfreq popclicksensitivity
        prerollmeas quantsize2 reascripttimeout renderprvwvol
        scrubgain scrubrelgain slidermaxv sliderminv slidershex snapextrad specpeak_hueh specpeak_huel
        specpeak_lo specpeak_na tempoenvsnap transientsensitivity transientthreshold vscrollstep
        vscrollstep2
    """),
    ('f64', 8, True, """
        loopgranlen panlaw playrate projbpm projgriddiv projgriddivsnap projgridswing projmaxlen
        projmasterpanlaw projmetrocountin projmetrov1 projmetrov2 projpeaksgain projrenderbrickwall
        projrenderfadein projrenderfadeout
        projrendernormtgt projrenderpadend projrenderpadstart projrendertrimend projrendertrimstart
        projsmpteoffs projsmpterate projtimeoffs psmaxv psminv scoreminnotelen scorequant zoom
    """),
    ('i32', 4, False, """
        __numcpu acidimport actionmenu adjreclat adjrecmanlat adjrecmanlatin allstereopairs altpeaks
        alwaysallowkb aot applyfxtail ara areasel audiocloseinactive audioclosestop audiothreadpr
        autoclosetrackwnds automute automuteflags autonbworkerthreads autosavebackuplimit
        autosavebackuplimit2 autosaveint autosavemode bigwndframes bpminfnimport bpmprojadj copyimpmedia
        cpuallowed csurfrate ctrlcopyitem cueitems customfadecurveshape customfadeshape custommenu
        customxfadecurveshape customxfadeshape defautomode defenvs deffadecurveshape deffadeshape
        defsendflag deftrackrecflags deftrackrecinput defvzoom defxfadecurveshape defxfadeshape
        disabledxscan disk_peaks_mmapkb disk_peaks_ramkb disk_rdblksex disk_rdmodeex disk_rdsizeex
        disk_wrblks disk_wrblks2 disk_wrmode disk_wrsize diskcheck diskcheckmb dock_mini_tab_size
        edit_flags edit_fontsize edit_sug env_autoadd env_deffoc env_ol_minh env_options env_reduce
        envclicksegmode envlanes envmgropts envtrimadjmode envwritepasschg errnowarn fullscreenrectb
        fullscreenrectl fullscreenrectr fullscreenrectt fxdenorm fxfloat_focus fxresize
        g_markerlist_updcnt griddot gridinbg gridinbg2 groupdispmode grvuscale guidelines2 handzoom help
        hiresspec_maxl hiresspec_minh hwfadex hwoutfx_bypass infoblock insertmtrack insertusedir
        isfullscreen itemclickmovecurs itemdblclk itemeditpr itemfade_minheight itemfade_minwidth
        itemfadecurve_minheight itemfadecurve_minwidth itemfadehandle_maxwidth itemfxtail itemicons
        itemicons_minheight itemlabel_hideheight itemlabel_minheight itemlock itemlowerhalf_minheight
        itemnotes itemoverlap_offspct itemprops itemprops_timemode itemranks itemsnap itemtexthide
        itemvolmode kbd_override_len kbd_usealt labelitems2 loadlastproj locklooptotime loopclickmode
        loopnewitems loopselpr loopstopfx loudgraph_alpha loudpeak_alpha lv2_opts manuallat manuallatin
        maxrecent maxrecentfx maxrecsize maxrecsize_use maxsnaptrack metronome_defout metronome_flags
        midiccdensity midiccenv midiccinterp midicctouchtimeout midieditor midioctoffs midioutthread
        midipeaks midisendflags miditicksperbeat midivu minlooppx mixerflag mousemovemod mousewheelmode
        multiprojopt multitouch multitouch_ignore_ms multitouch_ignorewheel_ms mutefadems10 mvu_rmsgain
        mvu_rmsmode mvu_rmsoffs2 mvu_rmsred mvu_rmssize nativedrawtext2 newfnopt newprojdo newtflag
        nometers norunmute offlineinact opencopyprompt optimizesilence pandispmode peakcachegenmode
        peakcachegenrs peakrecbm peaks_minheight peaksedges pitchenvrange playcursormode pmfol
        pooledenvs popclickflag prebufperb preroll projrelpath promptendrec quantflag quantolms
        quantolms2 rbn reascript reascriptwatchms recaddatloop recopts recupdatems relativeedges
        renderaheadlen renderaheadlen2 renderbsnew renderclosewhendone rendermetadataflags renderpeaks
        renderqdelay rendertail resetvuplay restrictcpu reximport rfprojfirst rightclickemulate
        ripplelockmode rulerlabelspacing rulerlayout runafterstop runallonstop sampleedges
        savebackuplimit saveopts saveundostatesproj scnameedit scnotes screenset_as_views
        screenset_as_win screenset_autosave scrubloopend scrubloopstart scrubmode seekmodes
        selitem_tintalpha selitemtop showctinmix showlastundo showpeaks showpeaksbuild showrecitems
        smmaxsz smmaxsz_pct smoothseek smoothseekmeas snapextraden solodimdb10 solodimen soloip
        specedit_fftsize specedit_flags specover_alpha specpeak_alpha specpeak_bv specpeak_ftp
        splitautoxfade splitmaxpix stopendofloop stopprojlen syncsmpmax2 syncsmpuse tabtotransflag
        takelanes tcpalign templateoptions tempoenvmax tempoenvmin textflags threadpr timeseledge
        tinttcp titlebarreghide tooltipdelay tooltips trackgapmax trackitemgap trackselonmouse
        transflags trimmidionsplit tsmarker undomask undomaxmem unselitem_tintalpha usedxplugs useinnc
        userewire verchk vgrid video_colorspace video_defimglen video_delayms viewadvance volenvrange
        vscrollflag vst_scan vstfolder_settings vstfullstate vuclipstick vudecay vumaxvol vuminvol
        vuupdfreq vzoommode warnmaxram64 windowflags wiring_options workbehvr workbuffxuims workbufmsex
        workrender workset_max workset_min workset_use workthreads zoommode zoomshowarm
    """),
    ('i32', 4, True, """
        audioprshift autoxfade defpitchcfg defstretchmode envattach envfadesz10 feedbackmode itemmixflag
        itemtimelock loop loopgran mastermutesolo miscopts mixeruiflag mixrowflags opennotes panlawflags
        panmode playresamplemode pooledenvattach projbeatbase projfrbase projfrdrop projgridframe
        projgridmin projgridsnapmin projgroupdisp projgroupover projgroupsel projintmix projmaxlenuse
        projmasternch projmasterpanlawflags projmasterpanmode projmastervuflags projmeaslen projmeasoffs
        projmeasoffsruler projmetrobeatlen projmetroclick projmetroen projmidieditor projrecforopencopy
        projrecmode projrenderaddtoproj projrenderdither projrenderfadeinshape projrenderfadelpf
        projrenderfadeoutshape projrenderlimit projrendernch projrendernorm projrenderqdelay
        projrenderrateinternal projrenderresample projrenderspeedcap projrendersrate projrenderstems
        projripedit projripeditcfg projsellock projshowgrid projsmpteahead projsmptefw_rec
        projsmpteinput projsmptemaxfree projsmpteresync projsmpteresync_rec projsmpteskip projsmptesync
        projsrate projsrateuse projtakelane projtimemode projtimemode2 projtimemodeflags
        projtrackgroupdisabled projtsdenom projvidflags projvidh projvidw relsnap rendertaillen
        rendertails rewireslave rewireslavedelay showmaintrack silenceflags silencethreshdb tcpuiflag
        tempoenvtimelock timebaseextra toppane toppane_alt vzoom2
    """),
    ('metronome', 0, True, "__metronome_ptr"),
    ('priority', 0, False, """
        __linux_rt_prio
    """),
    ('text', 256, False, """
        video_decprio
    """),
    ('text', 512, False, """
        mididefcolormap rendermastertracksub
    """),
    ('text', 1024, False, """
        altpeakspath defrenderpath defsavepath inprojmidi_wildcards lastthemefn5 recfile_wildcards
    """),
    ('text-length', 0, False, """
        __langpack_filename
    """),
    ('text-variable', 4096, False, """
        ide_font_face
    """),
    ('u8', 1, False, """
        __fx_loadstate_ctx templateditcursor
    """),
    ('u8', 1, True, """
        projalignbeatsrate projsmpterateuseproj
    """),
)


CONFIG_MASTER_FIELDS = {
    'projmasternch': 'I_NCHAN',
    'projmasterpanlaw': 'D_PANLAW',
    'projmasterpanlawflags': 'I_PANLAW_FLAGS',
    'projmasterpanmode': 'I_PANMODE',
    'projmastervuflags': 'I_VUMODE',
}

CONFIG_PROJECT_OFFSET_FIELDS = (
    'projmetrobeatlen',
    'projmetroclick',
    'projmetrov1',
    'projmetrov2',
)


def config_fields():
    return {key: (kind, width, active)
            for kind, width, active, names in CONFIG_FIELD_GROUPS
            for key in names.split()}
