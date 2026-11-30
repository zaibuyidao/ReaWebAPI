#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Resolve "ReaWeb_SetManagedMidiEndpoint" with REAPER's GetFunc.
   Call on REAPER's main thread. Keep endpointId unique to the endpoint provider.
   Publish only after REAPER has enumerated the exact output and the provider has
   reserved channel (1–16). The bridge checks the current index and name on
   publication. Publish separate generations for each channel on the
   same output. Revoke each affected channel with output=-1 and name=NULL before
   disconnecting, changing the route, or unloading. Republish with a higher
   generation for that channel.
   The bridge copies the strings and retains no provider pointers. Returns 1 on success. */
typedef int (*ReaWeb_SetManagedMidiEndpointFn)(const char* endpointId, uint32_t generation,
                                              int output, int channel, const char* name);

typedef struct ReaWeb_MidiEndpointChange {
  uint32_t generation;
  int output;
  int channel;
  const char* name;
} ReaWeb_MidiEndpointChange;

/* Resolve "ReaWeb_SetManagedMidiEndpointBatch" with REAPER's GetFunc.
   Provide 1–16 distinct channels for one endpoint on the host main thread.
   Revocations are staged before publications. Every publication is checked
   against the current MIDI catalog. A rejected batch has no effect. */
typedef int (*ReaWeb_SetManagedMidiEndpointBatchFn)(const char* endpointId,
                                                   const ReaWeb_MidiEndpointChange* changes, int count);

typedef struct ReaWeb_MidiEndpointReplacement {
  uint32_t expectedGeneration;
  ReaWeb_MidiEndpointChange replacement;
} ReaWeb_MidiEndpointReplacement;

/* Resolve "ReaWeb_ReplaceManagedMidiEndpointBatch" with REAPER's GetFunc.
   Verify 1-16 active channel generations and replace them together. End voices
   owned by the old generations before replacing them. The bridge does not send
   old-generation messages to the replacement routes. */
typedef int (*ReaWeb_ReplaceManagedMidiEndpointBatchFn)(const char* endpointId,
    const ReaWeb_MidiEndpointReplacement* replacements, int count);

/* Resolve "ReaWeb_ApplyManagedMidiEndpointTopology" with REAPER's GetFunc.
   Apply 1–16 distinct channels on the host main thread. Use expectedGeneration
   zero for an inactive channel, or its current active generation. To remove,
   supply the active generation, output=-1 and name=NULL in replacement.
   A rejected batch leaves the registry unchanged. The provider ends old
   voices and reserves all newly published channels. */
typedef int (*ReaWeb_ApplyManagedMidiEndpointTopologyFn)(const char* endpointId,
    const ReaWeb_MidiEndpointReplacement* changes, int count);

enum {
  REAWEB_MIDI_TOPOLOGY_UNKNOWN=0,
  REAWEB_MIDI_TOPOLOGY_COMMITTED=1,
  REAWEB_MIDI_TOPOLOGY_PENDING=2,
  REAWEB_MIDI_TOPOLOGY_EXPIRED=3,
  REAWEB_MIDI_TOPOLOGY_INVALIDATED=4,
  REAWEB_MIDI_TOPOLOGY_CANCELED=5
};

typedef struct ReaWeb_MidiEndpointTopologyResult {
  uint32_t confirmed[16][4]; /* zero-based channel, pitch divided by 32, pitch bit */
} ReaWeb_MidiEndpointTopologyResult;

/* Call on REAPER's main thread. Prepare validates the batch and returns a
   ticket (50–2000 ms). Confirm only pitches the provider has already ended.
   Finish(commit=1) revalidates the batch and requires all managed pitches to
   be confirmed. A receiver instance published or retired after preflight
   invalidates the ticket. Finish(commit=0) cancels and consumes a terminal receipt.
   Expired receipts remain available for ten seconds. The bridge never sends
   Note Off as part of this handshake. */
typedef int (*ReaWeb_PrepareManagedMidiEndpointTopologyFn)(const char* endpointId,
    const ReaWeb_MidiEndpointReplacement* changes,int count,int timeoutMs,uint64_t* ticket);
typedef int (*ReaWeb_ConfirmManagedMidiEndpointTopologyFn)(uint64_t ticket,int channel,
    const uint8_t* pitches,int count);
typedef int (*ReaWeb_FinishManagedMidiEndpointTopologyFn)(uint64_t ticket,int commit,
    ReaWeb_MidiEndpointTopologyResult* result);

/* On REAPER's main thread, publish an instance after verifying the receiver.
   Instance numbers increase per endpoint and output. Use instance=0 to retire
   the expected active instance before disconnect. PrepareForInstance binds
   the destination to a nonzero active instance. Use the regular Confirm and
   Finish calls. Finish revalidates the instance with the endpoint registry. */
typedef int (*ReaWeb_SetManagedMidiEndpointInstanceFn)(const char* endpointId,int output,
    uint64_t expectedInstance,uint64_t instance);
typedef int (*ReaWeb_PrepareManagedMidiEndpointTopologyForInstanceFn)(const char* endpointId,
    const ReaWeb_MidiEndpointReplacement* changes,int count,uint64_t instance,int timeoutMs,uint64_t* ticket);
/* Direct updates check the target output too. A destination with a published
   or retired instance requires one of these instance-bound entry points.
   End old voices before committing the update. */
typedef int (*ReaWeb_ReplaceManagedMidiEndpointBatchForInstanceFn)(const char* endpointId,
    const ReaWeb_MidiEndpointReplacement* changes,int count,uint64_t instance);
typedef int (*ReaWeb_ApplyManagedMidiEndpointTopologyForInstanceFn)(const char* endpointId,
    const ReaWeb_MidiEndpointReplacement* changes,int count,uint64_t instance);

#ifdef __cplusplus
}
#endif
