#ifndef PI4_GPU_COPY_H
#define PI4_GPU_COPY_H

#include <stddef.h>
#include <stdint.h>

/* The handle belongs to one thread. Byte offsets are relative to the input
   frame. Sending another frame overwrites the same offsets on the GPU. */
typedef struct Pi4GpuCopy Pi4GpuCopy;
Pi4GpuCopy *pi4_gpu_open(size_t frame_bytes, size_t max_packet_bytes);

/* Success means the input has been copied into owned upload storage. The
   GPU copy is asynchronous. The frame tail also submits a partial batch. */
int pi4_gpu_submit(Pi4GpuCopy *gpu, size_t offset_bytes, const void *data, size_t bytes);

/* Submit any partial batch and await its GPU copy-queue fence. All counters
   are cumulative for this handle. Completed counts are refreshed by I/O. */
int pi4_gpu_drain(Pi4GpuCopy *gpu);
uint64_t pi4_gpu_submitted_packets(const Pi4GpuCopy *gpu);
uint64_t pi4_gpu_completed_packets(const Pi4GpuCopy *gpu);
uint64_t pi4_gpu_completed_bytes(const Pi4GpuCopy *gpu);
void pi4_gpu_close(Pi4GpuCopy *gpu);

#endif
