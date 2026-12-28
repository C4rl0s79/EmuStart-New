#pragma once

// Rozpoznawanie gier i serii: wspólna implementacja w libs/catalog (8-55).
#include "es/catalog/igdb.hpp"
#include "es/cli/app/art_provider.hpp"

namespace es::cli::app {

using catalog::add_parent;
using catalog::drop_ancestors;
using catalog::find_series;
using catalog::igdb;
using catalog::igdb_art;
using catalog::igdb_platform;
using catalog::IgdbQuery;
using catalog::kWikidataHost;
using catalog::parent_entries;
using catalog::recognise_series;
using catalog::series_entry;
using catalog::SeriesFound;
using catalog::SeriesGame;
using catalog::SeriesInfo;
using catalog::SeriesParents;
using catalog::SeriesResult;

}  // namespace es::cli::app
