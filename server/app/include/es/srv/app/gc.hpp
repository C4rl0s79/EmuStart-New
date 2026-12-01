#pragma once

// Zadanie `gc` magazynu treści (ARCHITECTURE §6.4 pkt 6, T-87): zamrożenie listy, usuwanie paczkami z punktem
// kontrolnym, zakończenie. GC działa na wyłączność z zapisem magazynu (ARCHITECTURE §5): chunki i manifesty
// przesłane przed utworzeniem wersji nie należą jeszcze do żadnej wersji, więc przy aktywnym zadaniu piszącym
// GC nie zaczyna, a rozpoczęty przebieg kończy się bez dalszych usunięć (następny za dobę).

#include "es/srv/app/jobs.hpp"
#include "es/srv/infra/content_store.hpp"
#include "es/srv/infra/job_store.hpp"

#include <cstddef>

namespace es::srv::app {

[[nodiscard]] JobHandler make_gc_handler(infra::ContentStore& store, infra::JobStore& jobs,
                                         std::size_t batch = 1000);

}  // namespace es::srv::app
