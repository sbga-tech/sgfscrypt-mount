#include "request.h"
#include "cleanup.h"
#include "server.h"
#include <iostream>
#include <fcntl.h>
#include <io.h>

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) {
        std::cerr << "Usage: sgfscrypthost inspect|run|install|uninstall|service\n";
        return 2;
    }
    if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_APPLICATION_DIR)) return 1;
    const std::wstring_view command(argv[1]);
    if (command == L"inspect") {
        _setmode(_fileno(stdin), _O_BINARY);
        _setmode(_fileno(stdout), _O_BINARY);
        host::Json result;
        try {
            auto request = host::Json::parse(std::cin);
            if (request.at("command") != "info") throw std::invalid_argument("Expected info request");
            result = host::info(host::parse_request(request));
        } catch (const std::exception& e) {
            result = host::failure(e);
        }
        std::cout << result.dump(-1, ' ', false, host::Json::error_handler_t::replace);
        return 0;
    }
    try {
        if (command == L"cleanup") return host::cleanup_after_exit();
        return host::run(command);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
