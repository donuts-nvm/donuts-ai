#pragma once

#include "epoch_cntlr.h"
#include "fixed_types.h"

#include <memory>
#include <span>
#include <vector>

// Epoch support for crash-consistency mechanisms: divides the cores into versioned domains, as set in
// the [epoch] configuration section, each with its own epoch controller. For example, to commit the
// epoch of a core: Sim()->getEpochManager()->getEpochCntlr(core_id).commit({ reason })
class EpochManager
{
public:
   EpochManager();
   ~EpochManager();

   EpochManager(const EpochManager&)            = delete;
   EpochManager& operator=(const EpochManager&) = delete;

   // Null if no crash-consistency mechanism is selected
   [[nodiscard]] static std::unique_ptr<EpochManager> create();

   [[nodiscard]] EpochCntlr& getEpochCntlr(const core_id_t core_id) const { return *m_cntlr_by_core.at(core_id); }

   // One per versioned domain, indexed by the domain id
   [[nodiscard]] std::span<const std::unique_ptr<EpochCntlr>> getEpochCntlrs() const { return m_cntlrs; }

   // The latest epoch persisted by all domains, to which the system can recover. It is a consistent
   // state only with a single domain or if the mechanism relates the domains with observe()
   [[nodiscard]] UInt64 getRecoverableEID() const;

   // Commits the current epoch of every domain
   void commit(const CommitRequest& request);

private:
   std::vector<std::unique_ptr<EpochCntlr>> m_cntlrs;
   std::vector<EpochCntlr*> m_cntlr_by_core;

   void start(UInt64);
};
