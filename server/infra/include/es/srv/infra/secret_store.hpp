#pragma once

// Sejf serwera `secrets.bin`: wspólna implementacja w libs/storage.
#include "es/storage/secret_store.hpp"

namespace es::srv::infra {

using storage::SecretErrc;
using storage::SecretError;
using storage::SecretResult;
using storage::SecretStore;
using storage::SecretValue;

}  // namespace es::srv::infra
