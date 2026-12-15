#include "dirty_aware_chirp.h"

namespace donuts
{

DirtyAwareCHiRP::DirtyAwareCHiRP(const Parameters& parameters, CacheSetInfoCHiRP& set_info) :
    DirtyAwareLRU(parameters, set_info),
    m_chirp_info(set_info),
    m_predictions(parameters.associativity)
{}

UInt32
DirtyAwareCHiRP::selectVictim(CacheCntlr* /*cntlr*/)
{
   const UInt32 oldest = findOldest([](UInt32) { return true; });
   const UInt32 dead   = findOldest([this](const UInt32 way) { return m_predictions[way].dead; });
   const UInt32 victim = dead != NO_WAY ? dead : oldest;

   const Prediction& prediction = m_predictions[victim];
   if (prediction.unused)
      m_chirp_info.incrementCounter(getCounter(prediction));
   m_chirp_info.recordEviction(prediction.dead, prediction.unused, victim != oldest);
   return victim;
}

void
DirtyAwareCHiRP::insertInto(const UInt32 way)
{
   m_predictions[way] = predict(true);
   DirtyAwareLRU::insertInto(way);
}

void
DirtyAwareCHiRP::updateReplacementIndex(const UInt32 way)
{
   if (m_predictions[way].unused)
      m_chirp_info.decrementCounter(getCounter(m_predictions[way]));

   m_predictions[way] = predict(false);
   DirtyAwareLRU::updateReplacementIndex(way);
}

DirtyAwareCHiRP::Prediction
DirtyAwareCHiRP::predict(const bool unused) const
{
   Prediction prediction{ .signature = m_chirp_info.computeSignature(0), .unused = unused };
   prediction.dead = m_chirp_info.predictDead(getCounter(prediction));
   return prediction;
}

}// namespace donuts
