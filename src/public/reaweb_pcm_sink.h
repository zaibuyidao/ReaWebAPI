#ifndef REAWEB_PCM_SINK_H
#define REAWEB_PCM_SINK_H

#ifdef __cplusplus
extern "C" {
#endif

enum ReaWeb_SinkTrackHint {
  REAWEB_SINK_TRACK_HINT_SYNC_V1 = 1,
  REAWEB_SINK_TRACK_HINT_SYNC_SOURCE_V1 = 2
};

/* Resolve "ReaWeb_DeclareSinkTrackHint" through REAPER's GetFunc. Call in the
   sink factory, on the same thread, with the exact PCM_sink* it will return.
   PCM_SINK_EXT_GIVE_TRACK_HINT may read the track and, for SOURCE_V1, a
   nullable PCM_source. It must return without retaining either pointer,
   handing them to another thread, or reentering code that can invalidate them.
   Returns 1 if recorded for the active ReaWebAPI factory call, otherwise 0. */
typedef int (*ReaWeb_DeclareSinkTrackHintFn)(void* sink, int contract);

#ifdef __cplusplus
}
#endif
#endif
