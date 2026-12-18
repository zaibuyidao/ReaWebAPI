# Native SDK 三平台对照

[维护说明](README.md)

同一 SDK `61cc0d4ada1e4d8438186ed8ba5e5f9d72b148b9`。每个 API 每平台仅计一次。版本和架构见下表。

| 平台 | ReaWebAPI | REAPER | 已对齐 | 未对齐 | 待证 | 合计 |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| [Windows](windows.md) | 0.3.10.17 | 7.86/Windows-x64 | 861 | 18 | 0 | 879 |
| [macOS](macos.md) | 0.3.10.17 | 7.86/macOS-arm64 | 853 | 18 | 8 | 879 |
| [Linux](linux.md) | 0.3.10.17 | 7.86/linux-x86_64 | 853 | 18 | 8 | 879 |

三平台共同已对齐 853 项。托管对象的方法按返回该对象的 API 登记。待证表示证据范围有限。未对齐只涉及各平台清单列出的参数或模式。

## 证据范围

按各平台独立归档统计。用例名称、场景拆分及历史尝试数量不同，不能据用例数量比较对齐率。

| 统计范围 | Windows | macOS | Linux |
| --- | ---: | ---: | ---: |
| 专项用例及历史尝试 | 6077 | 3561 | 3553 |
| 其中仅供追溯 | 1046 | 0 | 0 |
| 按名称与路径去重 | 4719 | 3561 | 3553 |
| 宿主效果记录 | 1209 | 2470 | 2472 |
| 有输入或输出样本的形参 | 2364 | 2541 | 2554 |
| 未定位样本的形参 | 190 | 13 | 0 |
| 有取值摘录的形参 | 2363 | 1849 | 1864 |
| 待证 API 的关联形参 | 0 | 13 | 13 |
| 仅核返回与效果的待证 API | 0 | 0 | 0 |

## 未对齐项的首要任务

同一平台内每个未对齐 API 只计一次。桥接待修按已定位的适配缺口登记，边界待核须先做同条件对照。

| 处理性质 | Windows | macOS | Linux |
| --- | ---: | ---: | ---: |
| 桥接待修 | 0 | 0 | 0 |
| 边界待核 | 7 | 7 | 7 |
| 待外部契约 | 9 | 9 | 9 |
| 平台适配 | 0 | 0 | 0 |
| 保留保护 | 2 | 2 | 2 |
| 待补条件 | 0 | 0 | 0 |

三平台按 API 名称去重后共 0 项桥接待修。各平台明细列出具体范围。

### 未对齐 API 中的 SDK 与宿主记录

同一 API 的其他模式可能已有一致结果。涉及外部来源不代表整个 API 需等待外部修复。

| 涉及范围 | Windows | macOS | Linux |
| --- | ---: | ---: | ---: |
| SDK 公开约定不足 | 12 | 11 | 10 |
| REAPER 宿主行为 | 15 | 7 | 7 |
| 两者均涉及 | 10 | 3 | 2 |
| 涉及任一来源 | 17 | 15 | 15 |

## 全部 API 的对照与限制来源

按平台内涉及的 API 去重，来源可重叠。桥接对齐的记录仅证明相应调用，整项结论另计。

| 范围 | Windows | macOS | Linux |
| --- | ---: | ---: | ---: |
| 有 C++ 直调一致记录 | 479 | 815 | 813 |
| ReaWebAPI 桥接限制 | 18 | 18 | 18 |
| SDK 公开约定不足 | 12 | 11 | 10 |
| REAPER 宿主行为 | 42 | 38 | 31 |
| 操作系统限制 | 0 | 1 | 1 |
| 缺少验收条件 | 3 | 14 | 13 |
| 尚待确认 | 2 | 0 | 0 |

## 逐项复核

| API | Windows | macOS | Linux | 形参数 | SDK 行 | Windows 限制来源 | macOS 限制来源 | Linux 限制来源 | Windows 处理性质 | macOS 处理性质 | Linux 处理性质 |
| --- | --- | --- | --- | ---: | ---: | --- | --- | --- | --- | --- | --- |
| `__mergesort` | 已对齐 | 已对齐 | 已对齐 | 5 | 83 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `AddCustomizableMenu` | 已对齐 | 已对齐 | 已对齐 | 4 | 93 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `AddExtensionsMainMenu` | 已对齐 | 已对齐 | 已对齐 | 0 | 103 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `AddMediaItemToTrack` | 已对齐 | 已对齐 | 已对齐 | 1 | 111 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `AddProjectMarker` | 已对齐 | 已对齐 | 已对齐 | 6 | 119 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `AddProjectMarker2` | 已对齐 | 已对齐 | 已对齐 | 7 | 127 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `AddRegionOrMarker` | 已对齐 | 已对齐 | 已对齐 | 7 | 135 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `AddRemoveReaScript` | 已对齐 | 已对齐 | 已对齐 | 4 | 143 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `AddTakeToMediaItem` | 已对齐 | 已对齐 | 已对齐 | 1 | 151 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `AddTempoTimeSigMarker` | 已对齐 | 已对齐 | 已对齐 | 6 | 159 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `adjustZoom` | 已对齐 | 已对齐 | 已对齐 | 4 | 167 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `AdvancePlaybackPosition` | 已对齐 | 已对齐 | 已对齐 | 7 | 175 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `AnyTrackSolo` | 已对齐 | 已对齐 | 已对齐 | 1 | 194 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `APIExists` | 已对齐 | 已对齐 | 已对齐 | 1 | 201 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `APITest` | 已对齐 | 已对齐 | 已对齐 | 0 | 209 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ApplyNudge` | 已对齐 | 已对齐 | 已对齐 | 7 | 217 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ArmCommand` | 已对齐 | 已对齐 | 已对齐 | 2 | 230 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Audio_Init` | 已对齐 | 已对齐 | 已对齐 | 0 | 238 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Audio_IsPreBuffer` | 已对齐 | 已对齐 | 已对齐 | 0 | 246 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Audio_IsRunning` | 已对齐 | 已对齐 | 已对齐 | 0 | 254 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Audio_Quit` | 已对齐 | 已对齐 | 已对齐 | 0 | 262 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Audio_RegHardwareHook` | 已对齐 | 已对齐 | 已对齐 | 2 | 270 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `AudioAccessorStateChanged` | 已对齐 | 已对齐 | 已对齐 | 1 | 278 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `AudioAccessorUpdate` | 已对齐 | 已对齐 | 已对齐 | 1 | 286 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `AudioAccessorValidateState` | 已对齐 | 已对齐 | 已对齐 | 1 | 294 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `BypassFxAllTracks` | 已对齐 | 已对齐 | 已对齐 | 1 | 302 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CalcMediaSrcLoudness` | 已对齐 | 已对齐 | 已对齐 | 1 | 310 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CalculateNormalization` | 已对齐 | 已对齐 | 已对齐 | 5 | 318 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CalculatePeaks` | 已对齐 | 已对齐 | 已对齐 | 2 | 326 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CalculatePeaksFloatSrcPtr` | 已对齐 | 已对齐 | 已对齐 | 2 | 333 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ClearAllRecArmed` | 已对齐 | 已对齐 | 已对齐 | 0 | 341 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ClearConsole` | 已对齐 | 已对齐 | 已对齐 | 0 | 348 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ClearPeakCache` | 已对齐 | 已对齐 | 已对齐 | 0 | 356 | REAPER 宿主行为 | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ColorFromNative` | 已对齐 | 已对齐 | 已对齐 | 4 | 364 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ColorToNative` | 已对齐 | 已对齐 | 已对齐 | 3 | 372 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CountActionShortcuts` | 已对齐 | 已对齐 | 已对齐 | 2 | 380 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CountAutomationItems` | 已对齐 | 已对齐 | 已对齐 | 1 | 389 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CountEnvelopePoints` | 已对齐 | 已对齐 | 已对齐 | 1 | 397 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CountEnvelopePointsEx` | 已对齐 | 已对齐 | 已对齐 | 2 | 405 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CountMediaItems` | 已对齐 | 已对齐 | 已对齐 | 1 | 418 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CountProjectMarkers` | 已对齐 | 已对齐 | 已对齐 | 3 | 426 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CountSelectedMediaItems` | 已对齐 | 已对齐 | 已对齐 | 1 | 434 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CountSelectedTracks` | 已对齐 | 已对齐 | 已对齐 | 1 | 442 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CountSelectedTracks2` | 已对齐 | 已对齐 | 已对齐 | 2 | 450 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CountTakeEnvelopes` | 已对齐 | 已对齐 | 已对齐 | 1 | 458 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CountTakes` | 已对齐 | 已对齐 | 已对齐 | 1 | 466 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CountTCPFXParms` | 已对齐 | 已对齐 | 已对齐 | 2 | 474 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CountTempoTimeSigMarkers` | 已对齐 | 已对齐 | 已对齐 | 1 | 482 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CountTrackEnvelopes` | 已对齐 | 已对齐 | 已对齐 | 1 | 490 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CountTrackMediaItems` | 已对齐 | 已对齐 | 已对齐 | 1 | 498 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CountTracks` | 已对齐 | 已对齐 | 已对齐 | 1 | 506 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CreateLocalOscHandler` | 已对齐 | 已对齐 | 已对齐 | 2 | 514 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CreateMIDIInput` | 已对齐 | 已对齐 | 已对齐 | 1 | 522 | REAPER 宿主行为 | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CreateMIDIOutput` | 已对齐 | 已对齐 | 已对齐 | 3 | 530 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CreateNewMIDIItemInProj` | 已对齐 | 已对齐 | 已对齐 | 4 | 538 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CreateTakeAudioAccessor` | 已对齐 | 已对齐 | 已对齐 | 1 | 546 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CreateTrackAudioAccessor` | 已对齐 | 已对齐 | 已对齐 | 1 | 554 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CreateTrackSend` | 已对齐 | 已对齐 | 已对齐 | 2 | 562 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CrossfadeEditor_OnCommand` | 已对齐 | 已对齐 | 已对齐 | 1 | 570 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CrossfadeEditor_Show` | 已对齐 | 已对齐 | 已对齐 | 1 | 578 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_FlushUndo` | 已对齐 | 已对齐 | 已对齐 | 1 | 586 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_GetTouchState` | 已对齐 | 已对齐 | 已对齐 | 2 | 594 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_GoEnd` | 已对齐 | 已对齐 | 已对齐 | 0 | 601 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_GoStart` | 已对齐 | 已对齐 | 已对齐 | 0 | 608 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_NumTracks` | 已对齐 | 已对齐 | 已对齐 | 1 | 615 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnArrow` | 已对齐 | 已对齐 | 已对齐 | 2 | 622 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnFwd` | 已对齐 | 已对齐 | 已对齐 | 1 | 629 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnFXChange` | 已对齐 | 已对齐 | 已对齐 | 2 | 636 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnInputMonitorChange` | 已对齐 | 已对齐 | 已对齐 | 2 | 643 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnInputMonitorChangeEx` | 已对齐 | 已对齐 | 已对齐 | 3 | 650 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnMuteChange` | 已对齐 | 已对齐 | 已对齐 | 2 | 657 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnMuteChangeEx` | 已对齐 | 已对齐 | 已对齐 | 3 | 664 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnOscControlMessage` | 已对齐 | 已对齐 | 已对齐 | 2 | 671 | REAPER 宿主行为 | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnOscControlMessage2` | 已对齐 | 已对齐 | 已对齐 | 3 | 678 | REAPER 宿主行为 | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnPanChange` | 已对齐 | 已对齐 | 已对齐 | 3 | 685 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnPanChangeEx` | 已对齐 | 已对齐 | 已对齐 | 4 | 692 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnPause` | 已对齐 | 已对齐 | 已对齐 | 0 | 699 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnPlay` | 已对齐 | 已对齐 | 已对齐 | 0 | 706 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnPlayRateChange` | 已对齐 | 已对齐 | 已对齐 | 1 | 713 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnRecArmChange` | 已对齐 | 已对齐 | 已对齐 | 2 | 720 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnRecArmChangeEx` | 已对齐 | 已对齐 | 已对齐 | 3 | 727 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnRecord` | 已对齐 | 已对齐 | 已对齐 | 0 | 734 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnRecvPanChange` | 已对齐 | 已对齐 | 已对齐 | 4 | 741 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnRecvVolumeChange` | 已对齐 | 已对齐 | 已对齐 | 4 | 748 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnRew` | 已对齐 | 已对齐 | 已对齐 | 1 | 755 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnRewFwd` | 已对齐 | 已对齐 | 已对齐 | 2 | 762 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnScroll` | 已对齐 | 已对齐 | 已对齐 | 2 | 769 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnSelectedChange` | 已对齐 | 已对齐 | 已对齐 | 2 | 776 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnSendPanChange` | 已对齐 | 已对齐 | 已对齐 | 4 | 783 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnSendVolumeChange` | 已对齐 | 已对齐 | 已对齐 | 4 | 793 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnSoloChange` | 已对齐 | 已对齐 | 已对齐 | 2 | 803 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnSoloChangeEx` | 已对齐 | 已对齐 | 已对齐 | 3 | 810 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnStop` | 已对齐 | 已对齐 | 已对齐 | 0 | 817 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnTempoChange` | 已对齐 | 已对齐 | 已对齐 | 1 | 824 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnTrackSelection` | 已对齐 | 已对齐 | 已对齐 | 1 | 831 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnVolumeChange` | 已对齐 | 已对齐 | 已对齐 | 3 | 838 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnVolumeChangeEx` | 已对齐 | 已对齐 | 已对齐 | 4 | 845 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnWidthChange` | 已对齐 | 已对齐 | 已对齐 | 3 | 852 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnWidthChangeEx` | 已对齐 | 已对齐 | 已对齐 | 4 | 859 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_OnZoom` | 已对齐 | 已对齐 | 已对齐 | 2 | 866 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_ResetAllCachedVolPanStates` | 已对齐 | 已对齐 | 已对齐 | 0 | 873 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_ScrubAmt` | 已对齐 | 已对齐 | 已对齐 | 1 | 880 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_SetAutoMode` | 已对齐 | 已对齐 | 已对齐 | 2 | 887 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_SetPlayState` | 已对齐 | 已对齐 | 已对齐 | 4 | 894 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_SetRepeatState` | 已对齐 | 已对齐 | 已对齐 | 2 | 901 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_SetSurfaceMute` | 已对齐 | 已对齐 | 已对齐 | 3 | 908 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_SetSurfacePan` | 已对齐 | 已对齐 | 已对齐 | 3 | 915 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_SetSurfaceRecArm` | 已对齐 | 已对齐 | 已对齐 | 3 | 922 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_SetSurfaceSelected` | 已对齐 | 已对齐 | 已对齐 | 3 | 929 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_SetSurfaceSolo` | 已对齐 | 已对齐 | 已对齐 | 3 | 936 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_SetSurfaceVolume` | 已对齐 | 已对齐 | 已对齐 | 3 | 943 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_SetTrackListChange` | 已对齐 | 已对齐 | 已对齐 | 0 | 950 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_TrackFromID` | 已对齐 | 已对齐 | 已对齐 | 2 | 957 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `CSurf_TrackToID` | 已对齐 | 已对齐 | 已对齐 | 2 | 964 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `DB2SLIDER` | 已对齐 | 已对齐 | 已对齐 | 1 | 971 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `DeleteActionShortcut` | 已对齐 | 已对齐 | 已对齐 | 3 | 978 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `DeleteEnvelopePointEx` | 已对齐 | 已对齐 | 已对齐 | 3 | 987 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `DeleteEnvelopePointRange` | 已对齐 | 已对齐 | 已对齐 | 3 | 1001 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `DeleteEnvelopePointRangeEx` | 已对齐 | 已对齐 | 已对齐 | 4 | 1009 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `DeleteExtState` | 已对齐 | 已对齐 | 已对齐 | 3 | 1017 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `DeleteProjectMarker` | 已对齐 | 已对齐 | 已对齐 | 3 | 1025 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `DeleteProjectMarkerByIndex` | 已对齐 | 已对齐 | 已对齐 | 2 | 1033 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `DeleteTakeMarker` | 已对齐 | 已对齐 | 已对齐 | 2 | 1041 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `DeleteTakeStretchMarkers` | 已对齐 | 已对齐 | 已对齐 | 3 | 1049 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `DeleteTempoTimeSigMarker` | 已对齐 | 已对齐 | 已对齐 | 2 | 1057 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `DeleteTrack` | 已对齐 | 已对齐 | 已对齐 | 1 | 1065 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `DeleteTrackMediaItem` | 已对齐 | 已对齐 | 已对齐 | 2 | 1073 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `DestroyAudioAccessor` | 已对齐 | 已对齐 | 已对齐 | 1 | 1080 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `DestroyLocalOscHandler` | 已对齐 | 已对齐 | 已对齐 | 1 | 1088 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `DoActionShortcutDialog` | 已对齐 | 已对齐 | 已对齐 | 4 | 1096 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Dock_UpdateDockID` | 已对齐 | 已对齐 | 已对齐 | 2 | 1105 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `DockGetPosition` | 已对齐 | 已对齐 | 已对齐 | 1 | 1113 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `DockIsChildOfDock` | 已对齐 | 已对齐 | 已对齐 | 2 | 1121 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `DockWindowActivate` | 已对齐 | 已对齐 | 已对齐 | 1 | 1129 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `DockWindowAdd` | 已对齐 | 已对齐 | 已对齐 | 4 | 1136 | — | REAPER 宿主行为 | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `DockWindowAddEx` | 已对齐 | 已对齐 | 已对齐 | 4 | 1143 | — | REAPER 宿主行为 | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `DockWindowRefresh` | 已对齐 | 已对齐 | 已对齐 | 0 | 1150 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `DockWindowRefreshForHWND` | 已对齐 | 已对齐 | 已对齐 | 1 | 1157 | — | REAPER 宿主行为 | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `DockWindowRemove` | 已对齐 | 已对齐 | 已对齐 | 1 | 1164 | — | REAPER 宿主行为 | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `DuplicateCustomizableMenu` | 已对齐 | 已对齐 | 已对齐 | 2 | 1171 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `EditTempoTimeSigMarker` | 已对齐 | 已对齐 | 已对齐 | 2 | 1179 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `EnsureNotCompletelyOffscreen` | 已对齐 | 已对齐 | 已对齐 | 1 | 1187 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `EnumerateFiles` | 已对齐 | 已对齐 | 已对齐 | 2 | 1195 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `EnumerateSubdirectories` | 已对齐 | 已对齐 | 已对齐 | 2 | 1203 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `EnumInstalledFX` | 已对齐 | 已对齐 | 已对齐 | 3 | 1211 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `EnumPitchShiftModes` | 已对齐 | 已对齐 | 已对齐 | 2 | 1219 | REAPER 宿主行为 | REAPER 宿主行为 | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `EnumPitchShiftSubModes` | 已对齐 | 已对齐 | 已对齐 | 2 | 1227 | REAPER 宿主行为 | — | — | 已对齐 | 已对齐 | 已对齐 |
| `EnumProjectMarkers` | 已对齐 | 已对齐 | 已对齐 | 6 | 1235 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `EnumProjectMarkers2` | 已对齐 | 已对齐 | 已对齐 | 7 | 1243 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `EnumProjectMarkers3` | 已对齐 | 已对齐 | 已对齐 | 8 | 1251 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `EnumProjects` | 已对齐 | 已对齐 | 已对齐 | 3 | 1259 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `EnumProjExtState` | 已对齐 | 已对齐 | 已对齐 | 7 | 1267 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `EnumRegionRenderMatrix` | 已对齐 | 已对齐 | 已对齐 | 3 | 1275 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `EnumThemeColors` | 已对齐 | 已对齐 | 已对齐 | 3 | 1283 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `EnumTrackMIDIProgramNames` | 已对齐 | 已对齐 | 已对齐 | 4 | 1291 | REAPER 宿主行为 | — | — | 已对齐 | 已对齐 | 已对齐 |
| `EnumTrackMIDIProgramNamesEx` | 已对齐 | 已对齐 | 已对齐 | 5 | 1299 | REAPER 宿主行为 | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Envelope_Evaluate` | 已对齐 | 已对齐 | 已对齐 | 8 | 1307 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Envelope_FormatValue` | 已对齐 | 已对齐 | 已对齐 | 4 | 1315 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Envelope_GetParentTake` | 已对齐 | 已对齐 | 已对齐 | 3 | 1323 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Envelope_GetParentTrack` | 已对齐 | 已对齐 | 已对齐 | 3 | 1331 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Envelope_SortPoints` | 已对齐 | 已对齐 | 已对齐 | 1 | 1339 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Envelope_SortPointsEx` | 已对齐 | 已对齐 | 已对齐 | 2 | 1347 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ExecProcess` | 已对齐 | 已对齐 | 已对齐 | 2 | 1355 | — | — | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `file_exists` | 已对齐 | 已对齐 | 已对齐 | 1 | 1363 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `FindTempoTimeSigMarker` | 已对齐 | 已对齐 | 已对齐 | 2 | 1371 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `format_timestr` | 已对齐 | 已对齐 | 已对齐 | 3 | 1379 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `format_timestr_len` | 已对齐 | 已对齐 | 已对齐 | 5 | 1387 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `format_timestr_pos` | 已对齐 | 已对齐 | 已对齐 | 4 | 1402 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `FreeHeapPtr` | 已对齐 | 已对齐 | 已对齐 | 1 | 1417 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `genGuid` | 已对齐 | 已对齐 | 已对齐 | 1 | 1425 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `get_config_var` | 未对齐 | 未对齐 | 未对齐 | 2 | 1432 | ReaWebAPI 桥接限制、SDK 公开约定不足、REAPER 宿主行为 | ReaWebAPI 桥接限制、SDK 公开约定不足 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 待外部契约 | 待外部契约 | 待外部契约 |
| `get_config_var_string` | 已对齐 | 已对齐 | 已对齐 | 3 | 1445 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `get_ini_file` | 已对齐 | 已对齐 | 已对齐 | 0 | 1453 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `get_midi_config_var` | 已对齐 | 已对齐 | 已对齐 | 2 | 1461 | REAPER 宿主行为 | REAPER 宿主行为 | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `GetActionShortcutDesc` | 已对齐 | 已对齐 | 已对齐 | 5 | 1469 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetActiveTake` | 已对齐 | 已对齐 | 已对齐 | 1 | 1478 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetAllProjectPlayStates` | 已对齐 | 已对齐 | 已对齐 | 1 | 1486 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetAppVersion` | 已对齐 | 已对齐 | 已对齐 | 0 | 1494 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetArmedCommand` | 已对齐 | 已对齐 | 已对齐 | 2 | 1502 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetAudioAccessorEndTime` | 已对齐 | 已对齐 | 已对齐 | 1 | 1510 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetAudioAccessorHash` | 已对齐 | 已对齐 | 已对齐 | 2 | 1518 | REAPER 宿主行为 | REAPER 宿主行为 | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `GetAudioAccessorSamples` | 已对齐 | 已对齐 | 已对齐 | 6 | 1526 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetAudioAccessorStartTime` | 已对齐 | 已对齐 | 已对齐 | 1 | 1545 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetAudioDeviceInfo` | 已对齐 | 已对齐 | 已对齐 | 3 | 1553 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetColorTheme` | 已对齐 | 已对齐 | 已对齐 | 2 | 1561 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetColorThemeStruct` | 未对齐 | 未对齐 | 未对齐 | 1 | 1569 | ReaWebAPI 桥接限制、SDK 公开约定不足 | ReaWebAPI 桥接限制、SDK 公开约定不足 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 待外部契约 | 待外部契约 | 待外部契约 |
| `GetConfigWantsDock` | 已对齐 | 已对齐 | 已对齐 | 1 | 1577 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetContextMenu` | 已对齐 | 已对齐 | 已对齐 | 1 | 1585 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetCurrentProjectInLoadSave` | 已对齐 | 已对齐 | 已对齐 | 0 | 1593 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetCursorContext` | 已对齐 | 已对齐 | 已对齐 | 0 | 1601 | — | REAPER 宿主行为 | — | 已对齐 | 已对齐 | 已对齐 |
| `GetCursorContext2` | 已对齐 | 已对齐 | 已对齐 | 1 | 1609 | — | REAPER 宿主行为 | — | 已对齐 | 已对齐 | 已对齐 |
| `GetCursorPosition` | 已对齐 | 已对齐 | 已对齐 | 0 | 1617 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetCursorPositionEx` | 已对齐 | 已对齐 | 已对齐 | 1 | 1625 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetDisplayedMediaItemColor` | 已对齐 | 已对齐 | 已对齐 | 1 | 1633 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetDisplayedMediaItemColor2` | 已对齐 | 已对齐 | 已对齐 | 2 | 1641 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetEnvelopeInfo_Value` | 已对齐 | 已对齐 | 已对齐 | 2 | 1649 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetEnvelopeName` | 已对齐 | 已对齐 | 已对齐 | 3 | 1670 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetEnvelopePoint` | 已对齐 | 已对齐 | 已对齐 | 7 | 1677 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetEnvelopePointByTime` | 已对齐 | 已对齐 | 已对齐 | 2 | 1685 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetEnvelopePointByTimeEx` | 已对齐 | 已对齐 | 已对齐 | 3 | 1693 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetEnvelopePointEx` | 已对齐 | 已对齐 | 已对齐 | 8 | 1707 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetEnvelopeScalingMode` | 已对齐 | 已对齐 | 已对齐 | 1 | 1721 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetEnvelopeStateChunk` | 已对齐 | 已对齐 | 已对齐 | 4 | 1729 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetEnvelopeUIState` | 已对齐 | 已对齐 | 已对齐 | 1 | 1737 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetExePath` | 已对齐 | 已对齐 | 已对齐 | 0 | 1745 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetExtState` | 已对齐 | 已对齐 | 已对齐 | 2 | 1753 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetFocusedFX` | 已对齐 | 已对齐 | 已对齐 | 3 | 1761 | — | REAPER 宿主行为 | — | 已对齐 | 已对齐 | 已对齐 |
| `GetFocusedFX2` | 已对齐 | 已对齐 | 已对齐 | 3 | 1769 | — | REAPER 宿主行为 | — | 已对齐 | 已对齐 | 已对齐 |
| `GetFreeDiskSpaceForRecordPath` | 已对齐 | 已对齐 | 已对齐 | 2 | 1777 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetFXEnvelope` | 已对齐 | 已对齐 | 已对齐 | 4 | 1785 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetGlobalAutomationOverride` | 已对齐 | 已对齐 | 已对齐 | 0 | 1793 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetHZoomLevel` | 已对齐 | 已对齐 | 已对齐 | 0 | 1801 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetIconThemePointer` | 未对齐 | 未对齐 | 未对齐 | 1 | 1809 | ReaWebAPI 桥接限制、SDK 公开约定不足、REAPER 宿主行为 | ReaWebAPI 桥接限制、SDK 公开约定不足 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 待外部契约 | 待外部契约 | 待外部契约 |
| `GetIconThemePointerForDPI` | 未对齐 | 未对齐 | 未对齐 | 2 | 1817 | ReaWebAPI 桥接限制、SDK 公开约定不足、REAPER 宿主行为 | ReaWebAPI 桥接限制、SDK 公开约定不足 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 待外部契约 | 待外部契约 | 待外部契约 |
| `GetIconThemeStruct` | 未对齐 | 未对齐 | 未对齐 | 1 | 1825 | ReaWebAPI 桥接限制、SDK 公开约定不足、REAPER 宿主行为 | ReaWebAPI 桥接限制、SDK 公开约定不足 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 待外部契约 | 待外部契约 | 待外部契约 |
| `GetInputActivityLevel` | 已对齐 | 已对齐 | 已对齐 | 1 | 1833 | — | REAPER 宿主行为、缺少验收条件 | — | 已对齐 | 已对齐 | 已对齐 |
| `GetInputChannelName` | 已对齐 | 已对齐 | 已对齐 | 1 | 1841 | — | REAPER 宿主行为 | — | 已对齐 | 已对齐 | 已对齐 |
| `GetInputOutputLatency` | 已对齐 | 已对齐 | 已对齐 | 2 | 1848 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetItemEditingTime2` | 已对齐 | 已对齐 | 已对齐 | 2 | 1856 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetItemFromPoint` | 已对齐 | 已对齐 | 已对齐 | 4 | 1864 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetItemProjectContext` | 已对齐 | 已对齐 | 已对齐 | 1 | 1872 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetItemStateChunk` | 已对齐 | 已对齐 | 已对齐 | 4 | 1879 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetLastColorThemeFile` | 已对齐 | 已对齐 | 已对齐 | 0 | 1887 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetLastMarkerAndCurRegion` | 已对齐 | 已对齐 | 已对齐 | 4 | 1894 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetLastTouchedFX` | 已对齐 | 已对齐 | 已对齐 | 3 | 1902 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetLastTouchedTrack` | 已对齐 | 已对齐 | 已对齐 | 0 | 1910 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMainHwnd` | 已对齐 | 已对齐 | 已对齐 | 0 | 1917 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMasterMuteSoloFlags` | 已对齐 | 已对齐 | 已对齐 | 0 | 1924 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMasterTrack` | 已对齐 | 已对齐 | 已对齐 | 1 | 1932 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMasterTrackVisibility` | 已对齐 | 已对齐 | 已对齐 | 0 | 1939 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMaxMidiInputs` | 已对齐 | 已对齐 | 已对齐 | 0 | 1947 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMaxMidiOutputs` | 已对齐 | 已对齐 | 已对齐 | 0 | 1955 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMediaFileMetadata` | 已对齐 | 已对齐 | 已对齐 | 4 | 1962 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMediaItem` | 已对齐 | 已对齐 | 已对齐 | 2 | 1970 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMediaItem_Track` | 已对齐 | 已对齐 | 已对齐 | 1 | 1978 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMediaItemInfo_Value` | 已对齐 | 已对齐 | 已对齐 | 2 | 1986 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMediaItemNumTakes` | 已对齐 | 已对齐 | 已对齐 | 1 | 2034 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMediaItemTake` | 已对齐 | 已对齐 | 已对齐 | 2 | 2041 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMediaItemTake_Item` | 已对齐 | 已对齐 | 已对齐 | 1 | 2048 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMediaItemTake_Peaks` | 已对齐 | 已对齐 | 已对齐 | 7 | 2056 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMediaItemTake_Source` | 未对齐 | 未对齐 | 未对齐 | 1 | 2064 | ReaWebAPI 桥接限制、REAPER 宿主行为 | ReaWebAPI 桥接限制、REAPER 宿主行为、缺少验收条件 | ReaWebAPI 桥接限制、REAPER 宿主行为、缺少验收条件 | 保留保护 | 保留保护 | 保留保护 |
| `GetMediaItemTake_Track` | 已对齐 | 已对齐 | 已对齐 | 1 | 2072 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMediaItemTakeByGUID` | 已对齐 | 已对齐 | 已对齐 | 2 | 2080 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMediaItemTakeInfo_Value` | 已对齐 | 已对齐 | 已对齐 | 2 | 2087 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMediaItemTrack` | 已对齐 | 已对齐 | 已对齐 | 1 | 2145 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMediaSourceFileName` | 已对齐 | 已对齐 | 已对齐 | 3 | 2152 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMediaSourceLength` | 已对齐 | 已对齐 | 已对齐 | 2 | 2160 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMediaSourceNumChannels` | 已对齐 | 已对齐 | 已对齐 | 1 | 2168 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMediaSourceParent` | 已对齐 | 已对齐 | 已对齐 | 1 | 2176 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMediaSourceSampleRate` | 已对齐 | 已对齐 | 已对齐 | 1 | 2184 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMediaSourceType` | 已对齐 | 已对齐 | 已对齐 | 3 | 2192 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMediaTrackInfo_Value` | 已对齐 | 已对齐 | 已对齐 | 2 | 2200 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMIDIInputName` | 已对齐 | 已对齐 | 已对齐 | 3 | 2278 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMIDIInputNameNoAlias` | 已对齐 | 已对齐 | 已对齐 | 3 | 2286 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMIDIOutputName` | 已对齐 | 已对齐 | 已对齐 | 3 | 2294 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMIDIOutputNameNoAlias` | 已对齐 | 已对齐 | 已对齐 | 3 | 2302 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMixerScroll` | 已对齐 | 已对齐 | 已对齐 | 0 | 2310 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMouseModifier` | 已对齐 | 已对齐 | 已对齐 | 4 | 2318 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetMousePosition` | 已对齐 | 已对齐 | 已对齐 | 2 | 2332 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetNumAudioInputs` | 已对齐 | 已对齐 | 已对齐 | 0 | 2340 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetNumAudioOutputs` | 已对齐 | 已对齐 | 已对齐 | 0 | 2348 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetNumMIDIInputs` | 已对齐 | 已对齐 | 已对齐 | 0 | 2356 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetNumMIDIOutputs` | 已对齐 | 已对齐 | 已对齐 | 0 | 2364 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetNumRegionsOrMarkers` | 已对齐 | 已对齐 | 已对齐 | 1 | 2372 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetNumTakeMarkers` | 已对齐 | 已对齐 | 已对齐 | 1 | 2380 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetNumTracks` | 已对齐 | 已对齐 | 已对齐 | 0 | 2388 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetOS` | 已对齐 | 已对齐 | 已对齐 | 0 | 2396 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetOutputChannelName` | 已对齐 | 已对齐 | 已对齐 | 1 | 2404 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetOutputLatency` | 已对齐 | 已对齐 | 已对齐 | 0 | 2411 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetParentTrack` | 已对齐 | 已对齐 | 已对齐 | 1 | 2419 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetPeakFileName` | 已对齐 | 已对齐 | 已对齐 | 3 | 2426 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetPeakFileNameEx` | 已对齐 | 已对齐 | 已对齐 | 4 | 2434 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetPeakFileNameEx2` | 已对齐 | 已对齐 | 已对齐 | 5 | 2442 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetPeaksBitmap` | 已对齐 | 已对齐 | 已对齐 | 5 | 2450 | REAPER 宿主行为 | REAPER 宿主行为 | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `GetPlayLoopCnt` | 已对齐 | 已对齐 | 已对齐 | 2 | 2458 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetPlayPosition` | 已对齐 | 已对齐 | 已对齐 | 0 | 2466 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetPlayPosition2` | 已对齐 | 已对齐 | 已对齐 | 0 | 2474 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetPlayPosition2Ex` | 已对齐 | 已对齐 | 已对齐 | 1 | 2482 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetPlayPositionEx` | 已对齐 | 已对齐 | 已对齐 | 1 | 2490 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetPlayState` | 已对齐 | 已对齐 | 已对齐 | 0 | 2498 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetPlayStateEx` | 已对齐 | 已对齐 | 已对齐 | 1 | 2506 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetPreferredDiskReadMode` | 已对齐 | 已对齐 | 已对齐 | 3 | 2514 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetPreferredDiskReadModePeak` | 已对齐 | 已对齐 | 已对齐 | 3 | 2522 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetPreferredDiskWriteMode` | 已对齐 | 已对齐 | 已对齐 | 3 | 2530 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetProjectLength` | 已对齐 | 已对齐 | 已对齐 | 1 | 2538 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetProjectName` | 已对齐 | 已对齐 | 已对齐 | 3 | 2546 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetProjectPath` | 已对齐 | 已对齐 | 已对齐 | 2 | 2553 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetProjectPathEx` | 已对齐 | 已对齐 | 已对齐 | 3 | 2561 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetProjectStateChangeCount` | 已对齐 | 已对齐 | 已对齐 | 1 | 2569 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetProjectTimeOffset` | 已对齐 | 已对齐 | 已对齐 | 2 | 2577 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetProjectTimeSignature` | 已对齐 | 已对齐 | 已对齐 | 2 | 2585 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetProjectTimeSignature2` | 已对齐 | 已对齐 | 已对齐 | 3 | 2593 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetProjExtState` | 已对齐 | 已对齐 | 已对齐 | 5 | 2602 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetRegionOrMarker` | 已对齐 | 已对齐 | 已对齐 | 3 | 2610 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetRegionOrMarkerInfo_Value` | 已对齐 | 已对齐 | 已对齐 | 3 | 2618 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetResourcePath` | 已对齐 | 已对齐 | 已对齐 | 0 | 2626 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSelectedEnvelope` | 已对齐 | 已对齐 | 已对齐 | 1 | 2634 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSelectedMediaItem` | 已对齐 | 已对齐 | 已对齐 | 2 | 2642 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSelectedTrack` | 已对齐 | 已对齐 | 已对齐 | 2 | 2650 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSelectedTrack2` | 已对齐 | 已对齐 | 已对齐 | 3 | 2658 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSelectedTrackEnvelope` | 已对齐 | 已对齐 | 已对齐 | 1 | 2666 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSet_ArrangeView2` | 已对齐 | 已对齐 | 已对齐 | 6 | 2674 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSet_LoopTimeRange` | 已对齐 | 已对齐 | 已对齐 | 5 | 2682 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSet_LoopTimeRange2` | 已对齐 | 已对齐 | 已对齐 | 6 | 2689 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetAutomationItemInfo` | 已对齐 | 已对齐 | 已对齐 | 5 | 2696 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetAutomationItemInfo_String` | 已对齐 | 已对齐 | 已对齐 | 5 | 2716 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetEnvelopeInfo_String` | 已对齐 | 已对齐 | 已对齐 | 4 | 2727 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetEnvelopeState` | 已对齐 | 已对齐 | 已对齐 | 3 | 2742 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetEnvelopeState2` | 已对齐 | 已对齐 | 已对齐 | 4 | 2750 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetItemState` | 已对齐 | 已对齐 | 已对齐 | 3 | 2758 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetItemState2` | 已对齐 | 已对齐 | 已对齐 | 4 | 2766 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetMediaItemInfo` | 已对齐 | 已对齐 | 已对齐 | 3 | 2774 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetMediaItemInfo_String` | 已对齐 | 已对齐 | 已对齐 | 4 | 2824 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetMediaItemTakeInfo` | 已对齐 | 已对齐 | 已对齐 | 3 | 2836 | — | REAPER 宿主行为 | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `GetSetMediaItemTakeInfo_String` | 已对齐 | 已对齐 | 已对齐 | 4 | 2897 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetMediaTrackInfo` | 已对齐 | 已对齐 | 已对齐 | 3 | 2910 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetMediaTrackInfo_String` | 已对齐 | 已对齐 | 已对齐 | 4 | 3000 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetObjectState` | 已对齐 | 已对齐 | 已对齐 | 2 | 3021 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetObjectState2` | 已对齐 | 已对齐 | 已对齐 | 3 | 3031 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetProjectAuthor` | 已对齐 | 已对齐 | 已对齐 | 4 | 3042 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetProjectGrid` | 已对齐 | 已对齐 | 已对齐 | 5 | 3050 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetProjectInfo` | 已对齐 | 已对齐 | 已对齐 | 4 | 3058 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetProjectInfo_String` | 已对齐 | 已对齐 | 已对齐 | 4 | 3117 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetProjectNotes` | 已对齐 | 已对齐 | 已对齐 | 4 | 3149 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetRegionOrMarkerInfo` | 已对齐 | 已对齐 | 已对齐 | 4 | 3157 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetRegionOrMarkerInfo_String` | 已对齐 | 已对齐 | 已对齐 | 5 | 3165 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetRepeat` | 已对齐 | 已对齐 | 已对齐 | 1 | 3173 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetRepeatEx` | 已对齐 | 已对齐 | 已对齐 | 2 | 3181 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetTempoTimeSigMarkerBasis` | 已对齐 | 已对齐 | 已对齐 | 4 | 3189 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetTempoTimeSigMarkerFlag` | 已对齐 | 已对齐 | 已对齐 | 4 | 3197 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetTrackGroupMembership` | 已对齐 | 已对齐 | 已对齐 | 4 | 3205 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetTrackGroupMembershipEx` | 已对齐 | 已对齐 | 已对齐 | 5 | 3241 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetTrackGroupMembershipHigh` | 已对齐 | 已对齐 | 已对齐 | 4 | 3277 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetTrackMIDISupportFile` | 已对齐 | 已对齐 | 已对齐 | 4 | 3313 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetTrackSendInfo` | 已对齐 | 已对齐 | 已对齐 | 5 | 3321 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetTrackSendInfo_String` | 已对齐 | 已对齐 | 已对齐 | 6 | 3349 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetTrackState` | 已对齐 | 已对齐 | 已对齐 | 3 | 3359 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSetTrackState2` | 已对齐 | 已对齐 | 已对齐 | 4 | 3367 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetSubProjectFromSource` | 已对齐 | 已对齐 | 已对齐 | 1 | 3375 | REAPER 宿主行为 | REAPER 宿主行为 | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `GetTake` | 已对齐 | 已对齐 | 已对齐 | 2 | 3382 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTakeEnvelope` | 已对齐 | 已对齐 | 已对齐 | 2 | 3390 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTakeEnvelopeByName` | 已对齐 | 已对齐 | 已对齐 | 2 | 3397 | — | REAPER 宿主行为 | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `GetTakeMarker` | 已对齐 | 已对齐 | 已对齐 | 5 | 3404 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTakeMarkerInfo` | 已对齐 | 已对齐 | 已对齐 | 3 | 3412 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTakeName` | 已对齐 | 已对齐 | 已对齐 | 1 | 3420 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTakeNumStretchMarkers` | 已对齐 | 已对齐 | 已对齐 | 1 | 3428 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTakeStretchMarker` | 已对齐 | 已对齐 | 已对齐 | 4 | 3436 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTakeStretchMarkerSlope` | 已对齐 | 已对齐 | 已对齐 | 2 | 3444 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTCPFXParm` | 已对齐 | 已对齐 | 已对齐 | 5 | 3452 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTempoMatchPlayRate` | 已对齐 | 已对齐 | 已对齐 | 6 | 3460 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTempoTimeSigMarker` | 已对齐 | 已对齐 | 已对齐 | 9 | 3468 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetThemeColor` | 已对齐 | 已对齐 | 已对齐 | 2 | 3476 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetThingFromPoint` | 已对齐 | 已对齐 | 已对齐 | 4 | 3484 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetToggleCommandState` | 已对齐 | 已对齐 | 已对齐 | 1 | 3492 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetToggleCommandState2` | 已对齐 | 已对齐 | 已对齐 | 2 | 3500 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetToggleCommandStateEx` | 已对齐 | 已对齐 | 已对齐 | 2 | 3508 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetToggleCommandStateThroughHooks` | 已对齐 | 已对齐 | 已对齐 | 2 | 3516 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTooltipWindow` | 已对齐 | 已对齐 | 已对齐 | 0 | 3524 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTouchedOrFocusedFX` | 已对齐 | 已对齐 | 已对齐 | 6 | 3532 | — | REAPER 宿主行为 | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrack` | 已对齐 | 已对齐 | 已对齐 | 2 | 3540 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackAutomationMode` | 已对齐 | 已对齐 | 已对齐 | 1 | 3548 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackColor` | 已对齐 | 已对齐 | 已对齐 | 1 | 3556 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackDepth` | 已对齐 | 已对齐 | 已对齐 | 1 | 3564 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackEnvelope` | 已对齐 | 已对齐 | 已对齐 | 2 | 3571 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackEnvelopeByChunkName` | 已对齐 | 已对齐 | 已对齐 | 2 | 3578 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackEnvelopeByName` | 已对齐 | 已对齐 | 已对齐 | 2 | 3587 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackFromPoint` | 已对齐 | 已对齐 | 已对齐 | 3 | 3594 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackGUID` | 已对齐 | 已对齐 | 已对齐 | 1 | 3602 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackInfo` | 已对齐 | 已对齐 | 已对齐 | 2 | 3609 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackMediaItem` | 已对齐 | 已对齐 | 已对齐 | 2 | 3630 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackMIDILyrics` | 已对齐 | 已对齐 | 已对齐 | 4 | 3637 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackMIDINoteName` | 已对齐 | 已对齐 | 已对齐 | 3 | 3645 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackMIDINoteNameEx` | 已对齐 | 已对齐 | 已对齐 | 4 | 3653 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackMIDINoteRange` | 已对齐 | 已对齐 | 已对齐 | 4 | 3661 | — | REAPER 宿主行为 | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackName` | 已对齐 | 已对齐 | 已对齐 | 3 | 3668 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackNumMediaItems` | 已对齐 | 已对齐 | 已对齐 | 1 | 3676 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackNumSends` | 已对齐 | 已对齐 | 已对齐 | 2 | 3683 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackReceiveName` | 已对齐 | 已对齐 | 已对齐 | 4 | 3691 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackReceiveUIMute` | 已对齐 | 已对齐 | 已对齐 | 3 | 3699 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackReceiveUIVolPan` | 已对齐 | 已对齐 | 已对齐 | 4 | 3707 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackSendInfo_Value` | 已对齐 | 已对齐 | 已对齐 | 4 | 3715 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackSendName` | 已对齐 | 已对齐 | 已对齐 | 4 | 3741 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackSendUIMute` | 已对齐 | 已对齐 | 已对齐 | 3 | 3751 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackSendUIVolPan` | 已对齐 | 已对齐 | 已对齐 | 4 | 3762 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackState` | 已对齐 | 已对齐 | 已对齐 | 2 | 3772 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackStateChunk` | 已对齐 | 已对齐 | 已对齐 | 4 | 3792 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackUIMute` | 已对齐 | 已对齐 | 已对齐 | 2 | 3800 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackUIPan` | 已对齐 | 已对齐 | 已对齐 | 4 | 3807 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetTrackUIVolPan` | 已对齐 | 已对齐 | 已对齐 | 3 | 3814 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetUnderrunTime` | 已对齐 | 已对齐 | 已对齐 | 3 | 3821 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetUserFileName` | 已对齐 | 已对齐 | 已对齐 | 6 | 3829 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetUserFileNameForRead` | 已对齐 | 已对齐 | 已对齐 | 3 | 3837 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GetUserInputs` | 已对齐 | 已对齐 | 已对齐 | 5 | 3845 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GoToMarker` | 已对齐 | 已对齐 | 已对齐 | 3 | 3855 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GoToRegion` | 已对齐 | 已对齐 | 已对齐 | 3 | 3863 | REAPER 宿主行为 | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GR_SelectColor` | 已对齐 | 已对齐 | 已对齐 | 2 | 3871 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `GSC_mainwnd` | 已对齐 | 已对齐 | 已对齐 | 1 | 3879 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `guidToString` | 已对齐 | 已对齐 | 已对齐 | 2 | 3887 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `HasExtState` | 已对齐 | 已对齐 | 已对齐 | 2 | 3895 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `HasTrackMIDIPrograms` | 已对齐 | 已对齐 | 已对齐 | 1 | 3903 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `HasTrackMIDIProgramsEx` | 已对齐 | 已对齐 | 已对齐 | 2 | 3911 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Help_Set` | 已对齐 | 已对齐 | 已对齐 | 2 | 3919 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `HiresPeaksFromSource` | 已对齐 | 已对齐 | 已对齐 | 2 | 3926 | REAPER 宿主行为 | REAPER 宿主行为 | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `image_resolve_fn` | 已对齐 | 已对齐 | 已对齐 | 3 | 3933 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `InsertAutomationItem` | 已对齐 | 已对齐 | 已对齐 | 4 | 3940 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `InsertEnvelopePoint` | 已对齐 | 已对齐 | 已对齐 | 7 | 3948 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `InsertEnvelopePointEx` | 已对齐 | 已对齐 | 已对齐 | 8 | 3956 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `InsertMedia` | 已对齐 | 已对齐 | 已对齐 | 2 | 3969 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `InsertMediaSection` | 已对齐 | 已对齐 | 已对齐 | 5 | 3977 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `InsertTrackAtIndex` | 已对齐 | 已对齐 | 已对齐 | 2 | 3985 | REAPER 宿主行为 | — | — | 已对齐 | 已对齐 | 已对齐 |
| `InsertTrackInProject` | 已对齐 | 已对齐 | 已对齐 | 3 | 3993 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `IsDarkMode` | 已对齐 | 已对齐 | 已对齐 | 0 | 4001 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `IsInRealTimeAudio` | 已对齐 | 已对齐 | 已对齐 | 0 | 4009 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `IsItemTakeActiveForPlayback` | 已对齐 | 已对齐 | 已对齐 | 2 | 4017 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `IsMediaExtension` | 已对齐 | 已对齐 | 已对齐 | 2 | 4025 | REAPER 宿主行为 | — | — | 已对齐 | 已对齐 | 已对齐 |
| `IsMediaItemSelected` | 已对齐 | 已对齐 | 已对齐 | 1 | 4034 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `IsProjectDirty` | 已对齐 | 已对齐 | 已对齐 | 1 | 4041 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `IsREAPER` | 已对齐 | 已对齐 | 已对齐 | 0 | 4049 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `IsTrackSelected` | 已对齐 | 已对齐 | 已对齐 | 1 | 4057 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `IsTrackVisible` | 已对齐 | 已对齐 | 已对齐 | 2 | 4064 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `IsWindowTextField` | 已对齐 | 已对齐 | 已对齐 | 1 | 4072 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `joystick_create` | 已对齐 | 待证 | 待证 | 1 | 4080 | — | 缺少验收条件 | 缺少验收条件 | 已对齐 | 待补证据 | 待补证据 |
| `joystick_destroy` | 已对齐 | 待证 | 待证 | 1 | 4088 | — | 缺少验收条件 | 缺少验收条件 | 已对齐 | 待补证据 | 待补证据 |
| `joystick_enum` | 已对齐 | 待证 | 待证 | 2 | 4096 | — | REAPER 宿主行为、缺少验收条件 | 缺少验收条件 | 已对齐 | 待补证据 | 待补证据 |
| `joystick_getaxis` | 已对齐 | 待证 | 待证 | 2 | 4104 | — | 缺少验收条件 | 缺少验收条件 | 已对齐 | 待补证据 | 待补证据 |
| `joystick_getbuttonmask` | 已对齐 | 待证 | 待证 | 1 | 4112 | — | 缺少验收条件 | 缺少验收条件 | 已对齐 | 待补证据 | 待补证据 |
| `joystick_getinfo` | 已对齐 | 待证 | 待证 | 3 | 4120 | — | 缺少验收条件 | 缺少验收条件 | 已对齐 | 待补证据 | 待补证据 |
| `joystick_getpov` | 已对齐 | 待证 | 待证 | 2 | 4128 | — | 缺少验收条件 | REAPER 宿主行为、缺少验收条件 | 已对齐 | 待补证据 | 待补证据 |
| `joystick_update` | 已对齐 | 待证 | 待证 | 1 | 4136 | — | 缺少验收条件 | 缺少验收条件 | 已对齐 | 待补证据 | 待补证据 |
| `kbd_enumerateActions` | 已对齐 | 已对齐 | 已对齐 | 3 | 4144 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `kbd_formatKeyName` | 已对齐 | 已对齐 | 已对齐 | 2 | 4151 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `kbd_getCommandName` | 已对齐 | 已对齐 | 已对齐 | 3 | 4158 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `kbd_getTextFromCmd` | 已对齐 | 已对齐 | 已对齐 | 2 | 4167 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `KBD_OnMainActionEx` | 已对齐 | 已对齐 | 已对齐 | 6 | 4174 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `kbd_OnMidiEvent` | 已对齐 | 已对齐 | 已对齐 | 2 | 4185 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `kbd_OnMidiList` | 已对齐 | 已对齐 | 已对齐 | 2 | 4193 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `kbd_ProcessActionsMenu` | 已对齐 | 已对齐 | 已对齐 | 2 | 4201 | — | REAPER 宿主行为 | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `kbd_processMidiEventActionEx` | 已对齐 | 已对齐 | 已对齐 | 3 | 4208 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `kbd_reprocessMenu` | 已对齐 | 已对齐 | 已对齐 | 2 | 4215 | — | REAPER 宿主行为 | — | 已对齐 | 已对齐 | 已对齐 |
| `kbd_RunCommandThroughHooks` | 已对齐 | 已对齐 | 已对齐 | 6 | 4223 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `kbd_translateAccelerator` | 已对齐 | 已对齐 | 已对齐 | 3 | 4231 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE__Destroy` | 已对齐 | 已对齐 | 已对齐 | 1 | 4242 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE__DestroyFont` | 已对齐 | 已对齐 | 已对齐 | 1 | 4249 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE__DrawText` | 已对齐 | 已对齐 | 已对齐 | 6 | 4256 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE__GetBits` | 已对齐 | 已对齐 | 已对齐 | 1 | 4263 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE__GetDC` | 已对齐 | 已对齐 | 已对齐 | 1 | 4270 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE__GetHeight` | 已对齐 | 已对齐 | 已对齐 | 1 | 4277 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE__GetRowSpan` | 已对齐 | 已对齐 | 已对齐 | 1 | 4284 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE__GetWidth` | 已对齐 | 已对齐 | 已对齐 | 1 | 4291 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE__IsFlipped` | 已对齐 | 已对齐 | 已对齐 | 1 | 4298 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE__resize` | 已对齐 | 已对齐 | 已对齐 | 3 | 4305 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE__SetBkColor` | 已对齐 | 已对齐 | 已对齐 | 2 | 4312 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE__SetFromHFont` | 已对齐 | 已对齐 | 已对齐 | 3 | 4319 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE__SetTextColor` | 已对齐 | 已对齐 | 已对齐 | 2 | 4327 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE__SetTextCombineMode` | 已对齐 | 已对齐 | 已对齐 | 3 | 4334 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_Arc` | 已对齐 | 已对齐 | 已对齐 | 10 | 4341 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_Blit` | 已对齐 | 已对齐 | 已对齐 | 10 | 4348 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_Blur` | 已对齐 | 已对齐 | 已对齐 | 8 | 4355 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_BorderedRect` | 已对齐 | 已对齐 | 已对齐 | 9 | 4362 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_Circle` | 已对齐 | 已对齐 | 已对齐 | 8 | 4369 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_Clear` | 已对齐 | 已对齐 | 已对齐 | 2 | 4376 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_ClearRect` | 已对齐 | 已对齐 | 已对齐 | 7 | 4383 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_ClipLine` | 已对齐 | 已对齐 | 已对齐 | 8 | 4390 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_CombinePixels` | 已对齐 | 已对齐 | 已对齐 | 4 | 4398 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_Copy` | 已对齐 | 已对齐 | 已对齐 | 2 | 4405 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_CreateBitmap` | 已对齐 | 已对齐 | 已对齐 | 3 | 4412 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_CreateFont` | 已对齐 | 已对齐 | 已对齐 | 0 | 4420 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_DrawCBezier` | 已对齐 | 已对齐 | 已对齐 | 14 | 4427 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_DrawChar` | 已对齐 | 已对齐 | 已对齐 | 7 | 4434 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_DrawGlyph` | 已对齐 | 已对齐 | 已对齐 | 9 | 4441 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_DrawRect` | 已对齐 | 已对齐 | 已对齐 | 8 | 4448 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_DrawText` | 已对齐 | 已对齐 | 已对齐 | 7 | 4455 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_FillCBezier` | 已对齐 | 已对齐 | 已对齐 | 15 | 4462 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_FillCircle` | 已对齐 | 已对齐 | 已对齐 | 8 | 4469 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_FillConvexPolygon` | 已对齐 | 已对齐 | 已对齐 | 7 | 4476 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_FillRect` | 已对齐 | 已对齐 | 已对齐 | 8 | 4483 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_FillTrapezoid` | 已对齐 | 已对齐 | 已对齐 | 10 | 4490 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_FillTriangle` | 已对齐 | 已对齐 | 已对齐 | 10 | 4497 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_GetPixel` | 已对齐 | 已对齐 | 已对齐 | 3 | 4504 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_GradRect` | 已对齐 | 已对齐 | 已对齐 | 18 | 4511 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_Line` | 已对齐 | 已对齐 | 已对齐 | 9 | 4518 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_LineInt` | 已对齐 | 已对齐 | 已对齐 | 9 | 4525 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_LoadPNG` | 已对齐 | 已对齐 | 已对齐 | 2 | 4532 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_LoadPNGFromResource` | 已对齐 | 已对齐 | 已对齐 | 3 | 4539 | — | REAPER 宿主行为、操作系统限制 | REAPER 宿主行为、操作系统限制 | 已对齐 | 已对齐 | 已对齐 |
| `LICE_MeasureText` | 已对齐 | 已对齐 | 已对齐 | 3 | 4546 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_MultiplyAddRect` | 已对齐 | 已对齐 | 已对齐 | 13 | 4553 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_PutPixel` | 已对齐 | 已对齐 | 已对齐 | 6 | 4560 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_RotatedBlit` | 已对齐 | 已对齐 | 已对齐 | 16 | 4567 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_RoundRect` | 已对齐 | 已对齐 | 已对齐 | 10 | 4575 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_ScaledBlit` | 未对齐 | 未对齐 | 未对齐 | 12 | 4582 | ReaWebAPI 桥接限制、REAPER 宿主行为 | ReaWebAPI 桥接限制、REAPER 宿主行为 | ReaWebAPI 桥接限制、REAPER 宿主行为 | 边界待核 | 边界待核 | 边界待核 |
| `LICE_SimpleFill` | 已对齐 | 已对齐 | 已对齐 | 6 | 4589 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `LICE_ThickFLine` | 未对齐 | 未对齐 | 未对齐 | 9 | 4596 | ReaWebAPI 桥接限制 | ReaWebAPI 桥接限制 | ReaWebAPI 桥接限制 | 边界待核 | 边界待核 | 边界待核 |
| `LocalizeString` | 已对齐 | 已对齐 | 已对齐 | 3 | 4605 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Loop_OnArrow` | 已对齐 | 已对齐 | 已对齐 | 2 | 4613 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Main_OnCommand` | 已对齐 | 已对齐 | 已对齐 | 2 | 4621 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Main_OnCommandEx` | 已对齐 | 已对齐 | 已对齐 | 3 | 4629 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Main_openProject` | 已对齐 | 已对齐 | 已对齐 | 1 | 4637 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Main_SaveProject` | 已对齐 | 已对齐 | 已对齐 | 2 | 4646 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Main_SaveProjectEx` | 已对齐 | 已对齐 | 已对齐 | 3 | 4654 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Main_UpdateLoopInfo` | 已对齐 | 已对齐 | 已对齐 | 1 | 4662 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MarkProjectDirty` | 已对齐 | 已对齐 | 已对齐 | 1 | 4669 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MarkTrackItemsDirty` | 已对齐 | 已对齐 | 已对齐 | 2 | 4677 | REAPER 宿主行为 | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Master_GetPlayRate` | 已对齐 | 已对齐 | 已对齐 | 1 | 4685 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Master_GetPlayRateAtTime` | 已对齐 | 已对齐 | 已对齐 | 2 | 4692 | REAPER 宿主行为 | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Master_GetTempo` | 已对齐 | 已对齐 | 已对齐 | 0 | 4699 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Master_NormalizePlayRate` | 已对齐 | 已对齐 | 已对齐 | 2 | 4706 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Master_NormalizeTempo` | 已对齐 | 已对齐 | 已对齐 | 2 | 4714 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MB` | 已对齐 | 已对齐 | 已对齐 | 3 | 4722 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MediaExplorerGetLastPlayedFileInfo` | 已对齐 | 已对齐 | 已对齐 | 11 | 4730 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MediaItemDescendsFromTrack` | 已对齐 | 已对齐 | 已对齐 | 2 | 4738 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Menu_GetHash` | 已对齐 | 已对齐 | 已对齐 | 4 | 4746 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_CountEvts` | 已对齐 | 已对齐 | 已对齐 | 4 | 4754 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_DeleteCC` | 已对齐 | 已对齐 | 已对齐 | 2 | 4762 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_DeleteEvt` | 已对齐 | 已对齐 | 已对齐 | 2 | 4770 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_DeleteNote` | 已对齐 | 已对齐 | 已对齐 | 2 | 4778 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_DeleteTextSysexEvt` | 已对齐 | 已对齐 | 已对齐 | 2 | 4786 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_DisableSort` | 已对齐 | 已对齐 | 已对齐 | 1 | 4794 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_EnumSelCC` | 已对齐 | 已对齐 | 已对齐 | 2 | 4802 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_EnumSelEvts` | 已对齐 | 已对齐 | 已对齐 | 2 | 4810 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_EnumSelNotes` | 已对齐 | 已对齐 | 已对齐 | 2 | 4818 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_EnumSelTextSysexEvts` | 已对齐 | 已对齐 | 已对齐 | 2 | 4826 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_eventlist_Create` | 已对齐 | 已对齐 | 已对齐 | 0 | 4834 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_eventlist_Destroy` | 已对齐 | 已对齐 | 已对齐 | 1 | 4842 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_GetAllEvts` | 已对齐 | 已对齐 | 已对齐 | 3 | 4850 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_GetCC` | 已对齐 | 已对齐 | 已对齐 | 9 | 4865 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_GetCCShape` | 已对齐 | 已对齐 | 已对齐 | 4 | 4873 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_GetEvt` | 已对齐 | 已对齐 | 已对齐 | 7 | 4881 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_GetGrid` | 已对齐 | 已对齐 | 已对齐 | 3 | 4889 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_GetHash` | 已对齐 | 已对齐 | 已对齐 | 4 | 4897 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_GetNote` | 已对齐 | 已对齐 | 已对齐 | 9 | 4905 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_GetPPQPos_EndOfMeasure` | 已对齐 | 已对齐 | 已对齐 | 2 | 4913 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_GetPPQPos_StartOfMeasure` | 已对齐 | 已对齐 | 已对齐 | 2 | 4921 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_GetPPQPosFromProjQN` | 已对齐 | 已对齐 | 已对齐 | 2 | 4929 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_GetPPQPosFromProjTime` | 已对齐 | 已对齐 | 已对齐 | 2 | 4937 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_GetProjQNFromPPQPos` | 已对齐 | 已对齐 | 已对齐 | 2 | 4945 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_GetProjTimeFromPPQPos` | 已对齐 | 已对齐 | 已对齐 | 2 | 4953 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_GetRecentInputEvent` | 已对齐 | 已对齐 | 已对齐 | 7 | 4961 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_GetScale` | 已对齐 | 已对齐 | 已对齐 | 5 | 4969 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_GetTextSysexEvt` | 已对齐 | 已对齐 | 已对齐 | 8 | 4977 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_GetTrackHash` | 已对齐 | 已对齐 | 已对齐 | 4 | 4985 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `midi_init` | 已对齐 | 已对齐 | 已对齐 | 2 | 4993 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_InsertCC` | 已对齐 | 已对齐 | 已对齐 | 8 | 5001 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_InsertEvt` | 已对齐 | 已对齐 | 已对齐 | 6 | 5009 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_InsertNote` | 已对齐 | 已对齐 | 已对齐 | 9 | 5017 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_InsertTextSysexEvt` | 已对齐 | 已对齐 | 已对齐 | 7 | 5025 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_RefreshEditors` | 已对齐 | 已对齐 | 已对齐 | 1 | 5033 | REAPER 宿主行为 | — | — | 已对齐 | 已对齐 | 已对齐 |
| `midi_reinit` | 已对齐 | 已对齐 | 已对齐 | 0 | 5041 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_SelectAll` | 已对齐 | 已对齐 | 已对齐 | 2 | 5049 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_SetAllEvts` | 已对齐 | 已对齐 | 已对齐 | 3 | 5057 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_SetCC` | 已对齐 | 已对齐 | 已对齐 | 10 | 5072 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_SetCCShape` | 已对齐 | 已对齐 | 已对齐 | 5 | 5080 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_SetEvt` | 已对齐 | 已对齐 | 已对齐 | 8 | 5088 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_SetItemExtents` | 已对齐 | 已对齐 | 已对齐 | 3 | 5096 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_SetNote` | 已对齐 | 已对齐 | 已对齐 | 10 | 5104 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_SetTextSysexEvt` | 已对齐 | 已对齐 | 已对齐 | 9 | 5112 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDI_Sort` | 已对齐 | 已对齐 | 已对齐 | 1 | 5120 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDIEditor_EnumTakes` | 已对齐 | 已对齐 | 已对齐 | 3 | 5128 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDIEditor_GetActive` | 已对齐 | 已对齐 | 已对齐 | 0 | 5136 | — | REAPER 宿主行为 | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `MIDIEditor_GetMode` | 已对齐 | 已对齐 | 已对齐 | 1 | 5145 | REAPER 宿主行为 | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDIEditor_GetSetting_int` | 已对齐 | 已对齐 | 已对齐 | 2 | 5154 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDIEditor_GetSetting_str` | 已对齐 | 已对齐 | 已对齐 | 4 | 5176 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDIEditor_GetTake` | 已对齐 | 已对齐 | 已对齐 | 1 | 5190 | REAPER 宿主行为 | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDIEditor_LastFocused_OnCommand` | 已对齐 | 已对齐 | 已对齐 | 2 | 5198 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDIEditor_OnCommand` | 已对齐 | 已对齐 | 已对齐 | 2 | 5207 | REAPER 宿主行为 | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDIEditor_SetSetting_int` | 已对齐 | 已对齐 | 已对齐 | 3 | 5216 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MIDIEditorFlagsForTrack` | 已对齐 | 已对齐 | 已对齐 | 4 | 5228 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `mkpanstr` | 已对齐 | 已对齐 | 已对齐 | 2 | 5236 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `mkvolpanstr` | 已对齐 | 已对齐 | 已对齐 | 3 | 5243 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `mkvolstr` | 已对齐 | 已对齐 | 已对齐 | 2 | 5250 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MoveEditCursor` | 已对齐 | 已对齐 | 已对齐 | 2 | 5257 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MoveMediaItemToTrack` | 已对齐 | 已对齐 | 已对齐 | 2 | 5264 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `MuteAllTracks` | 已对齐 | 已对齐 | 已对齐 | 1 | 5272 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `my_getViewport` | 已对齐 | 已对齐 | 已对齐 | 3 | 5279 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `NamedCommandLookup` | 已对齐 | 已对齐 | 已对齐 | 1 | 5286 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `OnPauseButton` | 已对齐 | 已对齐 | 已对齐 | 0 | 5294 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `OnPauseButtonEx` | 已对齐 | 已对齐 | 已对齐 | 1 | 5302 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `OnPlayButton` | 已对齐 | 已对齐 | 已对齐 | 0 | 5310 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `OnPlayButtonEx` | 已对齐 | 已对齐 | 已对齐 | 1 | 5318 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `OnStopButton` | 已对齐 | 已对齐 | 已对齐 | 0 | 5326 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `OnStopButtonEx` | 已对齐 | 已对齐 | 已对齐 | 1 | 5334 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `OpenColorThemeFile` | 已对齐 | 已对齐 | 已对齐 | 1 | 5342 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `OpenMediaExplorer` | 已对齐 | 已对齐 | 已对齐 | 2 | 5349 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `OscLocalMessageToHost` | 已对齐 | 已对齐 | 已对齐 | 2 | 5357 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `parse_timestr` | 已对齐 | 已对齐 | 已对齐 | 1 | 5365 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `parse_timestr_len` | 已对齐 | 已对齐 | 已对齐 | 3 | 5373 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `parse_timestr_pos` | 已对齐 | 已对齐 | 已对齐 | 2 | 5388 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `parsepanstr` | 已对齐 | 已对齐 | 已对齐 | 1 | 5403 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PCM_Sink_Create` | 已对齐 | 已对齐 | 已对齐 | 6 | 5410 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PCM_Sink_CreateEx` | 未对齐 | 未对齐 | 未对齐 | 7 | 5417 | ReaWebAPI 桥接限制、REAPER 宿主行为 | ReaWebAPI 桥接限制、REAPER 宿主行为、缺少验收条件 | ReaWebAPI 桥接限制、REAPER 宿主行为、缺少验收条件 | 边界待核 | 边界待核 | 边界待核 |
| `PCM_Sink_CreateMIDIFile` | 已对齐 | 已对齐 | 已对齐 | 5 | 5424 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PCM_Sink_CreateMIDIFileEx` | 已对齐 | 已对齐 | 已对齐 | 6 | 5431 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PCM_Sink_Enum` | 已对齐 | 已对齐 | 已对齐 | 2 | 5438 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PCM_Sink_GetExtension` | 已对齐 | 已对齐 | 已对齐 | 2 | 5445 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PCM_Sink_ShowConfig` | 已对齐 | 已对齐 | 已对齐 | 3 | 5452 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PCM_Source_BuildPeaks` | 未对齐 | 未对齐 | 未对齐 | 2 | 5459 | ReaWebAPI 桥接限制、SDK 公开约定不足、REAPER 宿主行为、缺少验收条件 | ReaWebAPI 桥接限制、缺少验收条件 | ReaWebAPI 桥接限制、缺少验收条件 | 边界待核 | 边界待核 | 边界待核 |
| `PCM_Source_CreateFromFile` | 已对齐 | 已对齐 | 已对齐 | 1 | 5467 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PCM_Source_CreateFromFileEx` | 已对齐 | 已对齐 | 已对齐 | 2 | 5475 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PCM_Source_CreateFromSimple` | 已对齐 | 已对齐 | 已对齐 | 2 | 5483 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PCM_Source_CreateFromType` | 已对齐 | 已对齐 | 已对齐 | 1 | 5492 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PCM_Source_Destroy` | 已对齐 | 已对齐 | 已对齐 | 1 | 5501 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PCM_Source_GetPeaks` | 已对齐 | 已对齐 | 已对齐 | 7 | 5509 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PCM_Source_GetSectionInfo` | 已对齐 | 已对齐 | 已对齐 | 4 | 5517 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PeakBuild_Create` | 已对齐 | 已对齐 | 已对齐 | 4 | 5525 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PeakBuild_CreateEx` | 已对齐 | 已对齐 | 已对齐 | 5 | 5532 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PeakGet_Create` | 已对齐 | 已对齐 | 已对齐 | 3 | 5540 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PitchShiftSubModeMenu` | 已对齐 | 已对齐 | 已对齐 | 5 | 5547 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PlayPreview` | 已对齐 | 已对齐 | 已对齐 | 1 | 5555 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PlayPreviewEx` | 已对齐 | 已对齐 | 已对齐 | 3 | 5563 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PlayTrackPreview` | 已对齐 | 已对齐 | 已对齐 | 1 | 5571 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PlayTrackPreview2` | 已对齐 | 已对齐 | 已对齐 | 2 | 5579 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PlayTrackPreview2Ex` | 未对齐 | 未对齐 | 未对齐 | 4 | 5587 | ReaWebAPI 桥接限制、REAPER 宿主行为 | ReaWebAPI 桥接限制、REAPER 宿主行为、缺少验收条件 | ReaWebAPI 桥接限制、REAPER 宿主行为、缺少验收条件 | 边界待核 | 边界待核 | 边界待核 |
| `plugin_getapi` | 未对齐 | 未对齐 | 未对齐 | 1 | 5595 | ReaWebAPI 桥接限制、SDK 公开约定不足 | ReaWebAPI 桥接限制、SDK 公开约定不足 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 待外部契约 | 待外部契约 | 待外部契约 |
| `plugin_getFilterList` | 已对齐 | 已对齐 | 已对齐 | 0 | 5602 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `plugin_getImportableProjectFilterList` | 已对齐 | 已对齐 | 已对齐 | 0 | 5610 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `plugin_register` | 未对齐 | 未对齐 | 未对齐 | 2 | 5618 | ReaWebAPI 桥接限制、SDK 公开约定不足、REAPER 宿主行为、缺少验收条件、尚待确认 | ReaWebAPI 桥接限制、SDK 公开约定不足、REAPER 宿主行为、缺少验收条件 | ReaWebAPI 桥接限制、SDK 公开约定不足、REAPER 宿主行为、缺少验收条件 | 待外部契约 | 待外部契约 | 待外部契约 |
| `PluginWantsAlwaysRunFx` | 已对齐 | 已对齐 | 已对齐 | 1 | 5626 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PreventUIRefresh` | 已对齐 | 已对齐 | 已对齐 | 1 | 5633 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `projectconfig_var_addr` | 未对齐 | 未对齐 | 未对齐 | 2 | 5641 | ReaWebAPI 桥接限制、SDK 公开约定不足、REAPER 宿主行为、缺少验收条件 | ReaWebAPI 桥接限制、SDK 公开约定不足 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 边界待核 | 边界待核 | 边界待核 |
| `projectconfig_var_getoffs` | 已对齐 | 已对齐 | 已对齐 | 2 | 5648 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `PromptForAction` | 已对齐 | 已对齐 | 已对齐 | 3 | 5656 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `realloc_cmd_clear` | 已对齐 | 已对齐 | 已对齐 | 1 | 5664 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `realloc_cmd_ptr` | 已对齐 | 已对齐 | 已对齐 | 3 | 5672 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `realloc_cmd_register_buf` | 未对齐 | 未对齐 | 未对齐 | 2 | 5680 | ReaWebAPI 桥接限制、REAPER 宿主行为 | ReaWebAPI 桥接限制 | ReaWebAPI 桥接限制 | 保留保护 | 保留保护 | 保留保护 |
| `ReaperGetPitchShiftAPI` | 未对齐 | 未对齐 | 未对齐 | 1 | 5688 | ReaWebAPI 桥接限制、SDK 公开约定不足、REAPER 宿主行为 | ReaWebAPI 桥接限制、SDK 公开约定不足、REAPER 宿主行为 | ReaWebAPI 桥接限制、SDK 公开约定不足、REAPER 宿主行为 | 待外部契约 | 待外部契约 | 待外部契约 |
| `ReaScriptError` | 已对齐 | 已对齐 | 已对齐 | 1 | 5696 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `RecursiveCreateDirectory` | 已对齐 | 已对齐 | 已对齐 | 2 | 5704 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `reduce_open_files` | 已对齐 | 已对齐 | 已对齐 | 1 | 5712 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `RefreshToolbar` | 已对齐 | 已对齐 | 已对齐 | 1 | 5720 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `RefreshToolbar2` | 已对齐 | 已对齐 | 已对齐 | 2 | 5728 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `relative_fn` | 已对齐 | 已对齐 | 已对齐 | 3 | 5736 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `RemoveTrackSend` | 已对齐 | 已对齐 | 已对齐 | 3 | 5744 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `RenderFileSection` | 已对齐 | 已对齐 | 已对齐 | 5 | 5753 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ReorderSelectedTracks` | 已对齐 | 已对齐 | 已对齐 | 2 | 5761 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Resample_EnumModes` | 已对齐 | 已对齐 | 已对齐 | 1 | 5769 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Resampler_Create` | 已对齐 | 已对齐 | 已对齐 | 0 | 5776 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `resolve_fn` | 已对齐 | 已对齐 | 已对齐 | 3 | 5783 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `resolve_fn2` | 已对齐 | 已对齐 | 已对齐 | 4 | 5791 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ResolveRenderPattern` | 已对齐 | 已对齐 | 已对齐 | 5 | 5799 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ResolveWildcards` | 已对齐 | 已对齐 | 已对齐 | 5 | 5807 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ReverseNamedCommandLookup` | 已对齐 | 已对齐 | 已对齐 | 1 | 5815 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ScaleFromEnvelopeMode` | 已对齐 | 已对齐 | 已对齐 | 2 | 5823 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ScaleToEnvelopeMode` | 已对齐 | 已对齐 | 已对齐 | 2 | 5831 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `screenset_register` | 未对齐 | 未对齐 | 未对齐 | 3 | 5839 | ReaWebAPI 桥接限制、SDK 公开约定不足、REAPER 宿主行为 | ReaWebAPI 桥接限制、SDK 公开约定不足 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 待外部契约 | 待外部契约 | 待外部契约 |
| `screenset_registerNew` | 已对齐 | 已对齐 | 已对齐 | 3 | 5846 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `screenset_unregister` | 已对齐 | 已对齐 | 已对齐 | 1 | 5853 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `screenset_unregisterByParam` | 已对齐 | 已对齐 | 已对齐 | 1 | 5860 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `screenset_updateLastFocus` | 已对齐 | 已对齐 | 已对齐 | 1 | 5867 | — | — | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `SectionFromUniqueID` | 已对齐 | 已对齐 | 已对齐 | 1 | 5874 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SelectAllMediaItems` | 已对齐 | 已对齐 | 已对齐 | 2 | 5881 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SelectProjectInstance` | 已对齐 | 已对齐 | 已对齐 | 1 | 5888 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SendLocalOscMessage` | 已对齐 | 已对齐 | 已对齐 | 3 | 5895 | REAPER 宿主行为 | REAPER 宿主行为 | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `SendMIDIMessageToHardware` | 已对齐 | 已对齐 | 已对齐 | 3 | 5903 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `set_config_var_string` | 已对齐 | 已对齐 | 已对齐 | 3 | 5914 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetActiveTake` | 已对齐 | 已对齐 | 已对齐 | 1 | 5922 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetAutomationMode` | 已对齐 | 已对齐 | 已对齐 | 2 | 5930 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetCurrentBPM` | 已对齐 | 已对齐 | 已对齐 | 3 | 5938 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetCursorContext` | 已对齐 | 已对齐 | 已对齐 | 2 | 5946 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetEditCurPos` | 已对齐 | 已对齐 | 已对齐 | 3 | 5954 | REAPER 宿主行为 | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetEditCurPos2` | 已对齐 | 已对齐 | 已对齐 | 4 | 5961 | REAPER 宿主行为 | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetEnvelopePoint` | 已对齐 | 已对齐 | 已对齐 | 8 | 5968 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetEnvelopePointEx` | 已对齐 | 已对齐 | 已对齐 | 9 | 5976 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetEnvelopeStateChunk` | 已对齐 | 已对齐 | 已对齐 | 3 | 5990 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetExtState` | 已对齐 | 已对齐 | 已对齐 | 4 | 5998 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetGlobalAutomationOverride` | 已对齐 | 已对齐 | 已对齐 | 1 | 6006 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetItemStateChunk` | 已对齐 | 已对齐 | 已对齐 | 3 | 6014 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetMasterTrackVisibility` | 已对齐 | 已对齐 | 已对齐 | 1 | 6022 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetMediaItemInfo_Value` | 已对齐 | 已对齐 | 已对齐 | 3 | 6030 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetMediaItemLength` | 已对齐 | 已对齐 | 已对齐 | 3 | 6077 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetMediaItemPosition` | 已对齐 | 已对齐 | 已对齐 | 3 | 6086 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetMediaItemSelected` | 已对齐 | 已对齐 | 已对齐 | 2 | 6095 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetMediaItemTake_Source` | 已对齐 | 已对齐 | 已对齐 | 2 | 6102 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetMediaItemTakeInfo_Value` | 已对齐 | 已对齐 | 已对齐 | 3 | 6110 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetMediaTrackInfo_Value` | 已对齐 | 已对齐 | 已对齐 | 3 | 6165 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetMIDIEditorGrid` | 已对齐 | 已对齐 | 已对齐 | 2 | 6241 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetMixerScroll` | 已对齐 | 已对齐 | 已对齐 | 1 | 6249 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetMouseModifier` | 已对齐 | 已对齐 | 已对齐 | 3 | 6257 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetOnlyTrackSelected` | 已对齐 | 已对齐 | 已对齐 | 1 | 6281 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetProjectGrid` | 已对齐 | 已对齐 | 已对齐 | 2 | 6289 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetProjectMarker` | 已对齐 | 已对齐 | 已对齐 | 5 | 6297 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetProjectMarker2` | 已对齐 | 已对齐 | 已对齐 | 6 | 6305 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetProjectMarker3` | 已对齐 | 已对齐 | 已对齐 | 7 | 6313 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetProjectMarker4` | 已对齐 | 已对齐 | 已对齐 | 8 | 6321 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetProjectMarkerByIndex` | 已对齐 | 已对齐 | 已对齐 | 8 | 6329 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetProjectMarkerByIndex2` | 已对齐 | 已对齐 | 已对齐 | 9 | 6337 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetProjExtState` | 已对齐 | 已对齐 | 已对齐 | 4 | 6345 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetRegionOrMarkerInfo_Value` | 已对齐 | 已对齐 | 已对齐 | 4 | 6353 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetRegionRenderMatrix` | 已对齐 | 已对齐 | 已对齐 | 4 | 6361 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetRenderLastError` | 已对齐 | 已对齐 | 已对齐 | 1 | 6369 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTakeMarker` | 已对齐 | 已对齐 | 已对齐 | 5 | 6377 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTakeMarkerInfo` | 已对齐 | 已对齐 | 已对齐 | 4 | 6385 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTakeStretchMarker` | 已对齐 | 已对齐 | 已对齐 | 4 | 6393 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTakeStretchMarkerSlope` | 已对齐 | 已对齐 | 已对齐 | 3 | 6401 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTempoTimeSigMarker` | 已对齐 | 已对齐 | 已对齐 | 9 | 6409 | — | REAPER 宿主行为 | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `SetThemeColor` | 已对齐 | 已对齐 | 已对齐 | 3 | 6417 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetToggleCommandState` | 已对齐 | 已对齐 | 已对齐 | 3 | 6425 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTrackAutomationMode` | 已对齐 | 已对齐 | 已对齐 | 2 | 6433 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTrackColor` | 已对齐 | 已对齐 | 已对齐 | 2 | 6440 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTrackMIDILyrics` | 已对齐 | 已对齐 | 已对齐 | 3 | 6448 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTrackMIDINoteName` | 已对齐 | 已对齐 | 已对齐 | 4 | 6456 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTrackMIDINoteNameEx` | 已对齐 | 已对齐 | 已对齐 | 5 | 6464 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTrackSelected` | 已对齐 | 已对齐 | 已对齐 | 2 | 6472 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTrackSendInfo_Value` | 已对齐 | 已对齐 | 已对齐 | 5 | 6479 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTrackSendUIPan` | 已对齐 | 已对齐 | 已对齐 | 4 | 6502 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTrackSendUIVol` | 已对齐 | 已对齐 | 已对齐 | 4 | 6512 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTrackStateChunk` | 已对齐 | 已对齐 | 已对齐 | 3 | 6522 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTrackUIInputMonitor` | 已对齐 | 已对齐 | 已对齐 | 3 | 6530 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTrackUIMute` | 已对齐 | 已对齐 | 已对齐 | 3 | 6538 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTrackUIPan` | 已对齐 | 已对齐 | 已对齐 | 5 | 6546 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTrackUIPolarity` | 已对齐 | 已对齐 | 已对齐 | 3 | 6554 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTrackUIRecArm` | 已对齐 | 已对齐 | 已对齐 | 3 | 6562 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTrackUISolo` | 已对齐 | 已对齐 | 已对齐 | 3 | 6570 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTrackUIVolume` | 已对齐 | 已对齐 | 已对齐 | 5 | 6578 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SetTrackUIWidth` | 已对齐 | 已对齐 | 已对齐 | 5 | 6586 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ShowActionList` | 已对齐 | 已对齐 | 已对齐 | 2 | 6594 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ShowConsoleMsg` | 已对齐 | 已对齐 | 已对齐 | 1 | 6601 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ShowMessageBox` | 已对齐 | 已对齐 | 已对齐 | 3 | 6609 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ShowPopupMenu` | 已对齐 | 已对齐 | 已对齐 | 7 | 6617 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SLIDER2DB` | 已对齐 | 已对齐 | 已对齐 | 1 | 6625 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SnapToGrid` | 已对齐 | 已对齐 | 已对齐 | 2 | 6632 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `SoloAllTracks` | 已对齐 | 已对齐 | 已对齐 | 1 | 6639 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Splash_GetWnd` | 已对齐 | 已对齐 | 已对齐 | 0 | 6647 | — | REAPER 宿主行为 | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `SplitMediaItem` | 已对齐 | 已对齐 | 已对齐 | 2 | 6655 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `StartPreviewFade` | 已对齐 | 已对齐 | 已对齐 | 4 | 6663 | REAPER 宿主行为 | — | — | 已对齐 | 已对齐 | 已对齐 |
| `StopPreview` | 已对齐 | 已对齐 | 已对齐 | 1 | 6671 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `StopTrackPreview` | 已对齐 | 已对齐 | 已对齐 | 1 | 6679 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `StopTrackPreview2` | 已对齐 | 已对齐 | 已对齐 | 2 | 6687 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `stringToGuid` | 已对齐 | 已对齐 | 已对齐 | 2 | 6695 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `StuffMIDIMessage` | 已对齐 | 已对齐 | 已对齐 | 4 | 6702 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_AddByName` | 已对齐 | 已对齐 | 已对齐 | 3 | 6710 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_CopyToTake` | 已对齐 | 已对齐 | 已对齐 | 5 | 6718 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_CopyToTrack` | 已对齐 | 已对齐 | 已对齐 | 5 | 6726 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_Delete` | 已对齐 | 已对齐 | 已对齐 | 2 | 6734 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_EndParamEdit` | 已对齐 | 已对齐 | 已对齐 | 3 | 6742 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_FormatParamValue` | 已对齐 | 已对齐 | 已对齐 | 6 | 6750 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_FormatParamValueNormalized` | 已对齐 | 已对齐 | 已对齐 | 6 | 6758 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetChainVisible` | 已对齐 | 已对齐 | 已对齐 | 1 | 6766 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetCount` | 已对齐 | 已对齐 | 已对齐 | 1 | 6774 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetEnabled` | 已对齐 | 已对齐 | 已对齐 | 2 | 6781 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetEnvelope` | 已对齐 | 已对齐 | 已对齐 | 4 | 6789 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetFloatingWindow` | 已对齐 | 已对齐 | 已对齐 | 2 | 6797 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetFormattedParamValue` | 已对齐 | 已对齐 | 已对齐 | 5 | 6805 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetFXGUID` | 已对齐 | 已对齐 | 已对齐 | 2 | 6813 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetFXName` | 已对齐 | 已对齐 | 已对齐 | 4 | 6821 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetIOSize` | 已对齐 | 已对齐 | 已对齐 | 4 | 6829 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetNamedConfigParm` | 已对齐 | 已对齐 | 已对齐 | 5 | 6837 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetNumParams` | 已对齐 | 已对齐 | 已对齐 | 2 | 6845 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetOffline` | 已对齐 | 已对齐 | 已对齐 | 2 | 6853 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetOpen` | 已对齐 | 已对齐 | 已对齐 | 2 | 6861 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetParam` | 已对齐 | 已对齐 | 已对齐 | 5 | 6869 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetParameterStepSizes` | 已对齐 | 已对齐 | 已对齐 | 7 | 6877 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetParamEx` | 已对齐 | 已对齐 | 已对齐 | 6 | 6885 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetParamFromIdent` | 已对齐 | 已对齐 | 已对齐 | 3 | 6893 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetParamIdent` | 已对齐 | 已对齐 | 已对齐 | 5 | 6901 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetParamName` | 已对齐 | 已对齐 | 已对齐 | 5 | 6909 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetParamNormalized` | 已对齐 | 已对齐 | 已对齐 | 3 | 6917 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetParamSectionName` | 已对齐 | 已对齐 | 已对齐 | 5 | 6925 | — | REAPER 宿主行为 | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetPinMappings` | 已对齐 | 已对齐 | 已对齐 | 5 | 6933 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetPreset` | 已对齐 | 已对齐 | 已对齐 | 4 | 6941 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetPresetIndex` | 已对齐 | 已对齐 | 已对齐 | 3 | 6949 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_GetUserPresetFilename` | 已对齐 | 已对齐 | 已对齐 | 4 | 6957 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_NavigatePresets` | 已对齐 | 已对齐 | 已对齐 | 3 | 6965 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_SetEnabled` | 已对齐 | 已对齐 | 已对齐 | 3 | 6973 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_SetNamedConfigParm` | 已对齐 | 已对齐 | 已对齐 | 4 | 6981 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_SetOffline` | 已对齐 | 已对齐 | 已对齐 | 3 | 6989 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_SetOpen` | 已对齐 | 已对齐 | 已对齐 | 3 | 6997 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_SetParam` | 已对齐 | 已对齐 | 已对齐 | 4 | 7005 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_SetParamNormalized` | 已对齐 | 已对齐 | 已对齐 | 4 | 7013 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_SetPinMappings` | 已对齐 | 已对齐 | 已对齐 | 6 | 7021 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_SetPreset` | 已对齐 | 已对齐 | 已对齐 | 3 | 7029 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_SetPresetByIndex` | 已对齐 | 已对齐 | 已对齐 | 3 | 7037 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeFX_Show` | 已对齐 | 已对齐 | 已对齐 | 3 | 7045 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TakeIsMIDI` | 已对齐 | 已对齐 | 已对齐 | 1 | 7053 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ThemeLayout_GetLayout` | 已对齐 | 已对齐 | 已对齐 | 4 | 7061 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ThemeLayout_GetParameter` | 已对齐 | 已对齐 | 已对齐 | 6 | 7069 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ThemeLayout_RefreshAll` | 已对齐 | 已对齐 | 已对齐 | 0 | 7077 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ThemeLayout_SetLayout` | 已对齐 | 已对齐 | 已对齐 | 2 | 7085 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ThemeLayout_SetParameter` | 已对齐 | 已对齐 | 已对齐 | 3 | 7093 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `time_precise` | 已对齐 | 已对齐 | 已对齐 | 0 | 7101 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TimeMap2_beatsToTime` | 已对齐 | 已对齐 | 已对齐 | 3 | 7109 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TimeMap2_GetDividedBpmAtTime` | 已对齐 | 已对齐 | 已对齐 | 2 | 7117 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TimeMap2_GetNextChangeTime` | 已对齐 | 已对齐 | 已对齐 | 2 | 7125 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TimeMap2_QNToTime` | 已对齐 | 已对齐 | 已对齐 | 2 | 7133 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TimeMap2_timeToBeats` | 已对齐 | 已对齐 | 已对齐 | 6 | 7141 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TimeMap2_timeToQN` | 已对齐 | 已对齐 | 已对齐 | 2 | 7153 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TimeMap_curFrameRate` | 已对齐 | 已对齐 | 已对齐 | 2 | 7161 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TimeMap_GetDividedBpmAtTime` | 已对齐 | 已对齐 | 已对齐 | 1 | 7169 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TimeMap_GetMeasureInfo` | 已对齐 | 已对齐 | 已对齐 | 7 | 7177 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TimeMap_GetMetronomePattern` | 已对齐 | 已对齐 | 已对齐 | 4 | 7185 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TimeMap_GetTimeSigAtTime` | 已对齐 | 已对齐 | 已对齐 | 5 | 7193 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TimeMap_QNToMeasures` | 已对齐 | 已对齐 | 已对齐 | 4 | 7201 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TimeMap_QNToTime` | 已对齐 | 已对齐 | 已对齐 | 1 | 7209 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TimeMap_QNToTime_abs` | 已对齐 | 已对齐 | 已对齐 | 2 | 7217 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TimeMap_timeToQN` | 已对齐 | 已对齐 | 已对齐 | 1 | 7225 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TimeMap_timeToQN_abs` | 已对齐 | 已对齐 | 已对齐 | 2 | 7233 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ToggleTrackSendUIMute` | 已对齐 | 已对齐 | 已对齐 | 2 | 7241 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Track_GetPeakHoldDB` | 已对齐 | 已对齐 | 已对齐 | 3 | 7251 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Track_GetPeakInfo` | 已对齐 | 已对齐 | 已对齐 | 2 | 7259 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackCtl_SetToolTip` | 已对齐 | 已对齐 | 已对齐 | 4 | 7267 | REAPER 宿主行为 | REAPER 宿主行为 | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_AddByName` | 已对齐 | 已对齐 | 已对齐 | 4 | 7275 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_CopyToTake` | 已对齐 | 已对齐 | 已对齐 | 5 | 7283 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_CopyToTrack` | 已对齐 | 已对齐 | 已对齐 | 5 | 7291 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_Delete` | 已对齐 | 已对齐 | 已对齐 | 2 | 7299 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_EndParamEdit` | 已对齐 | 已对齐 | 已对齐 | 3 | 7307 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_FormatParamValue` | 已对齐 | 已对齐 | 已对齐 | 6 | 7315 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_FormatParamValueNormalized` | 已对齐 | 已对齐 | 已对齐 | 6 | 7323 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetByName` | 已对齐 | 已对齐 | 已对齐 | 3 | 7331 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetChainVisible` | 已对齐 | 已对齐 | 已对齐 | 1 | 7339 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetCount` | 已对齐 | 已对齐 | 已对齐 | 1 | 7347 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetEnabled` | 已对齐 | 已对齐 | 已对齐 | 2 | 7354 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetEQ` | 已对齐 | 已对齐 | 已对齐 | 2 | 7362 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetEQBandEnabled` | 已对齐 | 已对齐 | 已对齐 | 4 | 7370 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetEQParam` | 已对齐 | 已对齐 | 已对齐 | 7 | 7383 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetFloatingWindow` | 已对齐 | 已对齐 | 已对齐 | 2 | 7395 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetFormattedParamValue` | 已对齐 | 已对齐 | 已对齐 | 5 | 7403 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetFXGUID` | 已对齐 | 已对齐 | 已对齐 | 2 | 7411 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetFXName` | 已对齐 | 已对齐 | 已对齐 | 4 | 7419 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetInstrument` | 已对齐 | 已对齐 | 已对齐 | 1 | 7427 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetIOSize` | 已对齐 | 已对齐 | 已对齐 | 4 | 7435 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetNamedConfigParm` | 已对齐 | 已对齐 | 已对齐 | 5 | 7443 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetNumParams` | 已对齐 | 已对齐 | 已对齐 | 2 | 7516 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetOffline` | 已对齐 | 已对齐 | 已对齐 | 2 | 7524 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetOpen` | 已对齐 | 已对齐 | 已对齐 | 2 | 7532 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetParam` | 已对齐 | 已对齐 | 已对齐 | 5 | 7540 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetParameterStepSizes` | 已对齐 | 已对齐 | 已对齐 | 7 | 7548 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetParamEx` | 已对齐 | 已对齐 | 已对齐 | 6 | 7556 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetParamFromIdent` | 已对齐 | 已对齐 | 已对齐 | 3 | 7564 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetParamIdent` | 已对齐 | 已对齐 | 已对齐 | 5 | 7572 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetParamName` | 已对齐 | 已对齐 | 已对齐 | 5 | 7580 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetParamNormalized` | 已对齐 | 已对齐 | 已对齐 | 3 | 7588 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetParamSectionName` | 已对齐 | 已对齐 | 已对齐 | 5 | 7596 | — | REAPER 宿主行为 | REAPER 宿主行为 | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetPinMappings` | 已对齐 | 已对齐 | 已对齐 | 5 | 7604 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetPreset` | 已对齐 | 已对齐 | 已对齐 | 4 | 7612 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetPresetIndex` | 已对齐 | 已对齐 | 已对齐 | 3 | 7620 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetRecChainVisible` | 已对齐 | 已对齐 | 已对齐 | 1 | 7628 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetRecCount` | 已对齐 | 已对齐 | 已对齐 | 1 | 7636 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_GetUserPresetFilename` | 已对齐 | 已对齐 | 已对齐 | 4 | 7644 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_NavigatePresets` | 已对齐 | 已对齐 | 已对齐 | 3 | 7652 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_SetEnabled` | 已对齐 | 已对齐 | 已对齐 | 3 | 7660 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_SetEQBandEnabled` | 已对齐 | 已对齐 | 已对齐 | 5 | 7668 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_SetEQParam` | 已对齐 | 已对齐 | 已对齐 | 7 | 7681 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_SetNamedConfigParm` | 已对齐 | 已对齐 | 已对齐 | 4 | 7693 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_SetOffline` | 已对齐 | 已对齐 | 已对齐 | 3 | 7739 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_SetOpen` | 已对齐 | 已对齐 | 已对齐 | 3 | 7747 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_SetParam` | 已对齐 | 已对齐 | 已对齐 | 4 | 7755 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_SetParamNormalized` | 已对齐 | 已对齐 | 已对齐 | 4 | 7763 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_SetPinMappings` | 已对齐 | 已对齐 | 已对齐 | 6 | 7771 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_SetPreset` | 已对齐 | 已对齐 | 已对齐 | 3 | 7779 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_SetPresetByIndex` | 已对齐 | 已对齐 | 已对齐 | 3 | 7787 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackFX_Show` | 已对齐 | 已对齐 | 已对齐 | 3 | 7795 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackList_AdjustWindows` | 已对齐 | 已对齐 | 已对齐 | 1 | 7803 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `TrackList_UpdateAllExternalSurfaces` | 已对齐 | 已对齐 | 已对齐 | 0 | 7810 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Undo_BeginBlock` | 已对齐 | 已对齐 | 已对齐 | 0 | 7817 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Undo_BeginBlock2` | 已对齐 | 已对齐 | 已对齐 | 1 | 7825 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Undo_CanRedo2` | 已对齐 | 已对齐 | 已对齐 | 1 | 7833 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Undo_CanUndo2` | 已对齐 | 已对齐 | 已对齐 | 1 | 7841 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Undo_DoRedo2` | 已对齐 | 已对齐 | 已对齐 | 1 | 7849 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Undo_DoUndo2` | 已对齐 | 已对齐 | 已对齐 | 1 | 7857 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Undo_EndBlock` | 已对齐 | 已对齐 | 已对齐 | 2 | 7865 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Undo_EndBlock2` | 已对齐 | 已对齐 | 已对齐 | 3 | 7873 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Undo_GetCurEntry` | 已对齐 | 已对齐 | 已对齐 | 1 | 7881 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Undo_GetEntryDesc` | 已对齐 | 已对齐 | 已对齐 | 2 | 7889 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Undo_GetEntryTime` | 已对齐 | 已对齐 | 已对齐 | 2 | 7897 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Undo_GetNumEntries` | 已对齐 | 已对齐 | 已对齐 | 1 | 7905 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Undo_IsEntryAltTree` | 已对齐 | 已对齐 | 已对齐 | 2 | 7913 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Undo_OnStateChange` | 已对齐 | 已对齐 | 已对齐 | 1 | 7921 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Undo_OnStateChange2` | 已对齐 | 已对齐 | 已对齐 | 2 | 7929 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Undo_OnStateChange_Item` | 已对齐 | 已对齐 | 已对齐 | 3 | 7937 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Undo_OnStateChangeEx` | 已对齐 | 已对齐 | 已对齐 | 3 | 7944 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Undo_OnStateChangeEx2` | 已对齐 | 已对齐 | 已对齐 | 4 | 7952 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `Undo_SetCurPos` | 已对齐 | 已对齐 | 已对齐 | 3 | 7960 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `update_disk_counters` | 已对齐 | 已对齐 | 已对齐 | 2 | 7968 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `UpdateArrange` | 已对齐 | 已对齐 | 已对齐 | 0 | 7976 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `UpdateItemInProject` | 已对齐 | 已对齐 | 已对齐 | 1 | 7984 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `UpdateItemLanes` | 已对齐 | 已对齐 | 已对齐 | 1 | 7991 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `UpdateTimeline` | 已对齐 | 已对齐 | 已对齐 | 0 | 7999 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ValidatePtr` | 已对齐 | 已对齐 | 已对齐 | 2 | 8007 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ValidatePtr2` | 已对齐 | 已对齐 | 已对齐 | 3 | 8015 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `ViewPrefs` | 已对齐 | 已对齐 | 已对齐 | 2 | 8023 | — | — | — | 已对齐 | 已对齐 | 已对齐 |
| `WDL_VirtualWnd_ScaledBlitBG` | 未对齐 | 未对齐 | 未对齐 | 12 | 8031 | ReaWebAPI 桥接限制、SDK 公开约定不足、REAPER 宿主行为、尚待确认 | ReaWebAPI 桥接限制、SDK 公开约定不足、REAPER 宿主行为 | ReaWebAPI 桥接限制、REAPER 宿主行为 | 边界待核 | 边界待核 | 边界待核 |
