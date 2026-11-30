#ifndef REAWEB_PCM_SOURCE_H
#define REAWEB_PCM_SOURCE_H

#ifdef __cplusplus
extern "C" {
#endif

enum ReaWeb_SourceItemContext {
  REAWEB_SOURCE_ITEM_CONTEXT_SYNC_V1 = 1
};

/* Resolve "ReaWeb_DeclareSourceItemContext" through REAPER's GetFunc.
   Call on the factory thread with the exact PCM_source* being returned.
   PCM_SOURCE_EXT_SETITEMCONTEXT may read the item and take synchronously.
   Do not retain either pointer, pass it to another thread, or reenter code
   that can invalidate either object. Returns 1 if the declaration is recorded. */
typedef int (*ReaWeb_DeclareSourceItemContextFn)(void* source, int contract);

enum ReaWeb_SourceSlices {
  REAWEB_SOURCE_SLICES_OWNED_V1 = 1
};

/* Resolve "ReaWeb_DeclareSourceSlices" through REAPER's GetFunc.
   Declare the exact PCM_source* on the factory thread. Each successful
   PCM_SOURCE_EXT_ENUMSLICES decoder request transfers a fresh, independent
   PCM_source* to the caller. The parent and provider retain no ownership.
   The caller releases the decoder with PCM_Source_Destroy on the host thread.
   Count and offset-only requests and failures must not return a decoder. */
typedef int (*ReaWeb_DeclareSourceSlicesFn)(void* source, int contract);

enum ReaWeb_SourceMidiPreview {
  REAWEB_SOURCE_MIDI_PREVIEW_COPY_V1 = 1,
  REAWEB_SOURCE_MIDI_PREVIEW_RETAIN_V1 = 2,
  REAWEB_SOURCE_MIDI_PREVIEW_COMPLETION_V1 = 3
};

/* Private selectors for cooperating PCM sources. parm1 points to a
   uint64_t result. CONTENT_REVISION increases on each content change,
   including restoration of previously read bytes. AUDITION_COMPLETION
   reports a generation whose private list has no remaining readers. */
enum ReaWeb_SourceExtension {
  REAWEB_SOURCE_EXT_CONTENT_REVISION = 0x52415001,
  REAWEB_SOURCE_EXT_AUDITION_COMPLETION = 0x52415002
};

/* Resolve "ReaWeb_DeclareSourceMidiPreview" through REAPER's GetFunc and
   declare the exact PCM_source* on its factory thread. With COPY_V1 the
   source copies the needed events before SHOWMIDIPREVIEW returns. With
   RETAIN_V1 it may read the bridge's private list asynchronously. A nonzero
   positive NULL stop result confirms that no reader can still access that
   list. COMPLETION_V1 has the same rules, copies the uint64_t generation
   passed in parm2 on start, and exposes AUDITION_COMPLETION for polling.
   Destruction must also stop and join all readers before returning. */
typedef int (*ReaWeb_DeclareSourceMidiPreviewFn)(void* source, int contract);

#ifdef __cplusplus
}
#endif
#endif
