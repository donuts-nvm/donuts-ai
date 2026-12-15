#pragma once

// Why an epoch ends
enum class CheckpointReason
{
   PERIODIC_TIME,        // epoch/max_interval_time elapsed
   PERIODIC_INSTRUCTIONS,// epoch/max_interval_instructions executed
   CACHE_SET_THRESHOLD,  // too many modified blocks in a cache set
   CACHE_THRESHOLD,      // too many modified blocks in the cache
   LOG_SPACE,            // a log, buffer or translation table is full
   WRITE_COUNT,          // fixed number of writes
   IO_BARRIER,           // output must wait for a persisted epoch
   PERSIST_BARRIER,      // requested by the software
   REMOTE_EPOCH,         // data of a later epoch were observed
   NUM_REASONS
};

constexpr const char*
toString(const CheckpointReason reason)
{
   switch (reason)
   {
      case CheckpointReason::PERIODIC_TIME: return "periodic_time";
      case CheckpointReason::PERIODIC_INSTRUCTIONS: return "periodic_instructions";
      case CheckpointReason::CACHE_SET_THRESHOLD: return "cache_set_threshold";
      case CheckpointReason::CACHE_THRESHOLD: return "cache_threshold";
      case CheckpointReason::LOG_SPACE: return "log_space";
      case CheckpointReason::WRITE_COUNT: return "write_count";
      case CheckpointReason::IO_BARRIER: return "io_barrier";
      case CheckpointReason::PERSIST_BARRIER: return "persist_barrier";
      case CheckpointReason::REMOTE_EPOCH: return "remote_epoch";
      case CheckpointReason::NUM_REASONS: break;
   }
   return "unknown";
}
