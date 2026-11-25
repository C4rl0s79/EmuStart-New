#include "es/common/version.hpp"

#include <iostream>

int main() {
    std::cout << "es-server " << es::common::kVersion << '\n';
    return 0;
}
