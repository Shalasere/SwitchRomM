CXX ?= g++
CXX_OK := $(shell which $(CXX) 2>/dev/null)
ifeq ($(CXX_OK),)
# Fallback to clang++ if g++ is missing
CXX := clang++
CXX_OK := $(shell which $(CXX) 2>/dev/null)
endif
ifeq ($(CXX_OK),)
# Build can still proceed if the user sets CXX manually on the command line.
$(warning No host C++ compiler found in PATH. Set CXX=/path/to/compiler or install g++/clang++ (e.g., pacman -S mingw-w64-x86_64-gcc on MSYS2))
endif
CXXFLAGS ?= -std=c++17 -Wall -Wextra -I../include -I../tests/include -DUNIT_TEST

TARGET := romm_tests
SOURCES := ../source/api.cpp \
           ../source/api_json.cpp \
           ../source/account.cpp \
           ../source/account_store.cpp \
           ../source/pairing.cpp \
           ../source/server_url.cpp \
           ../source/planner.cpp \
           ../source/platform_prefs.cpp \
           ../source/config.cpp \
           ../source/filesystem.cpp \
           ../source/manifest.cpp \
           ../source/http_common.cpp \
           ../source/http_headers.cpp \
           ../source/update.cpp \
           ../source/self_update.cpp \
           ../source/queue_store.cpp \
           ../source/cover_loader.cpp \
           ../source/download_storage.cpp \
           ../source/text.cpp \
           ../source/stb_image_impl.cpp \
           ../tests/downloader_stubs.cpp \
           test_api.cpp \
           test_auth.cpp \
           test_pairing.cpp \
           test_planner.cpp \
           test_filesystem.cpp \
           test_json.cpp \
           test_api_http.cpp \
           test_api_catch.cpp \
           test_downloader_plan.cpp \
           test_status_queue.cpp \
           test_config.cpp \
           test_thread_safety.cpp \
           test_config_env.cpp \
           test_errors.cpp \
           test_config_sample.cpp \
           test_manifest.cpp \
           test_cover_loader.cpp \
           test_queue_policy.cpp \
           test_manifest_scan.cpp \
           test_worker_reap.cpp \
           test_queue_store.cpp \
           test_update.cpp \
           test_self_update.cpp \
           test_text.cpp \
           logger_stub.cpp

all: $(TARGET)

$(TARGET): $(SOURCES) $(wildcard ../include/romm/*.hpp) $(wildcard include/*.hpp)
	$(CXX) $(CXXFLAGS) -o $@ $(SOURCES)

.PHONY: clean
clean:
	rm -f $(TARGET)

# Real host HTTP/download path: no UNIT_TEST define and no downloader stubs.
HOST_SOURCES := ../source/api.cpp ../source/api_json.cpp ../source/server_url.cpp ../source/planner.cpp ../source/platform_prefs.cpp \
                ../source/filesystem.cpp ../source/manifest.cpp ../source/http_common.cpp ../source/http_headers.cpp \
                ../source/downloader.cpp ../source/download_storage.cpp ../source/download_transfer.cpp ../source/queue_store.cpp ../source/speed_test.cpp \
                host_download.cpp logger_stub.cpp
HOST_HEADERS := $(wildcard ../include/romm/*.hpp)
host_download: $(HOST_SOURCES) $(HOST_HEADERS)
	$(CXX) -std=c++17 -Wall -Wextra -pthread -I../include $(shell pkg-config --cflags libcurl) -o $@ $(HOST_SOURCES) $(shell pkg-config --libs libcurl)

.PHONY: integration
integration: host_download
	python3 integration_download.py ./host_download

# Explicit opt-in: this target builds the harness but never contacts a server.
live_server: $(filter-out host_download.cpp,$(HOST_SOURCES)) ../source/config.cpp live_server.cpp $(HOST_HEADERS)
	$(CXX) -std=c++17 -Wall -Wextra -pthread -I../include $(shell pkg-config --cflags libcurl) -o $@ $(filter-out host_download.cpp,$(HOST_SOURCES)) ../source/config.cpp live_server.cpp $(shell pkg-config --libs libcurl)

PAIRING_SOURCES := ../source/account.cpp ../source/account_store.cpp ../source/pairing.cpp ../source/server_url.cpp \
                   ../source/api.cpp ../source/api_json.cpp ../source/http_common.cpp ../source/http_headers.cpp host_pairing.cpp logger_stub.cpp
host_pairing: $(PAIRING_SOURCES) $(HOST_HEADERS)
	$(CXX) -std=c++17 -Wall -Wextra -pthread -I../include $(shell pkg-config --cflags libcurl) -o $@ $(PAIRING_SOURCES) $(shell pkg-config --libs libcurl)

.PHONY: integration-pairing
integration-pairing: host_pairing
	python3 integration_pairing.py ./host_pairing
