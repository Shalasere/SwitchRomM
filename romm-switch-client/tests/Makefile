# Host-side tests. Needs a host C++17 compiler, make, pkg-config and libcurl development files;
# no Switch libraries.
#
#   make && ./romm_tests        Catch2 unit tests against the app's own sources
#   make integration            downloads against a local fixture server
#   make integration-pairing    device pairing against a fixture server
#   make integration-saves      save sync against a fixture server

CXX ?= g++
ifeq ($(shell which $(CXX) 2>/dev/null),)
CXX := clang++
endif

CURL_CFLAGS := $(shell pkg-config --cflags libcurl)
CURL_LIBS := $(shell pkg-config --libs libcurl)

# The language level, warnings and include paths are required; CXXFLAGS (optimisation, sanitizers)
# can be overridden without losing them. UNIT_TEST only exposes extra test entry points.
CXXFLAGS ?= -O1 -g
TEST_CPPFLAGS := -I../include -Iinclude -DUNIT_TEST $(CURL_CFLAGS)
TEST_CXXFLAGS := -std=c++17 -Wall -Wextra -pthread $(CXXFLAGS)

# App sources under test: the same files the Switch build compiles.
APP_SOURCES := api.cpp api_json.cpp account.cpp account_store.cpp pairing.cpp server_url.cpp planner.cpp \
               platform_prefs.cpp config.cpp filesystem.cpp manifest.cpp http_common.cpp http_headers.cpp \
               update.cpp self_update.cpp queue_store.cpp cover_loader.cpp download_storage.cpp \
               download_transfer.cpp file_download.cpp download_manager.cpp speed_test.cpp text.cpp stb_image_impl.cpp \
               json.cpp rom_detail_json.cpp settings.cpp \
               save_sync.cpp save_files.cpp save_api.cpp save_sync_job.cpp
TEST_SOURCES := $(wildcard test_*.cpp) logger_stub.cpp

TARGET := romm_tests
OBJDIR := build
OBJS := $(APP_SOURCES:%.cpp=$(OBJDIR)/app/%.o) $(OBJDIR)/app/yyjson.o $(OBJDIR)/app/md5.o $(TEST_SOURCES:%.cpp=$(OBJDIR)/test/%.o)

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CXX) $(TEST_CXXFLAGS) -o $@ $^ $(CURL_LIBS)

# Objects rebuild when any header they include changes (-MMD -MP dependency files).
$(OBJDIR)/app/%.o: ../source/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(TEST_CPPFLAGS) $(TEST_CXXFLAGS) -MMD -MP -c $< -o $@

# Vendored C (MD5), outside the C++ flags.
$(OBJDIR)/app/md5.o: ../source/md5.c ../include/md5.h
	@mkdir -p $(dir $@)
	$(CC) -O2 -I../include -c $< -o $@

# yyjson is C; built once, outside the C++ flags.
$(OBJDIR)/app/yyjson.o: ../source/yyjson.c ../include/yyjson.h
	@mkdir -p $(dir $@)
	$(CC) -O2 -I../include -c $< -o $@

$(OBJDIR)/test/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(TEST_CPPFLAGS) $(TEST_CXXFLAGS) -MMD -MP -c $< -o $@

-include $(OBJS:.o=.d)

.PHONY: all clean integration integration-pairing integration-saves
clean:
	rm -rf $(OBJDIR) $(TARGET) host_download host_pairing host_save_sync live_server

# Real download path against the fixture server: no UNIT_TEST define.
HOST_FLAGS := -std=c++17 -Wall -Wextra -pthread -I../include $(CURL_CFLAGS)
HOST_SOURCES := ../source/api.cpp ../source/api_json.cpp ../source/rom_detail_json.cpp ../source/json.cpp ../source/server_url.cpp ../source/planner.cpp \
                ../source/platform_prefs.cpp ../source/filesystem.cpp ../source/manifest.cpp \
                ../source/http_common.cpp ../source/http_headers.cpp ../source/file_download.cpp \
                ../source/download_storage.cpp ../source/download_transfer.cpp ../source/download_manager.cpp \
                ../source/queue_store.cpp \
                ../source/speed_test.cpp host_download.cpp logger_stub.cpp
HOST_HEADERS := $(wildcard ../include/romm/*.hpp ../include/romm/*/*.hpp)
YYJSON_OBJ := $(OBJDIR)/app/yyjson.o
host_download: $(HOST_SOURCES) $(HOST_HEADERS) $(YYJSON_OBJ)
	$(CXX) $(HOST_FLAGS) -o $@ $(HOST_SOURCES) $(YYJSON_OBJ) $(CURL_LIBS)

integration: host_download
	python3 integration_download.py ./host_download

# Explicit opt-in: this target builds the harness but never contacts a server.
live_server: $(filter-out host_download.cpp,$(HOST_SOURCES)) ../source/config.cpp live_server.cpp $(HOST_HEADERS) \
             $(YYJSON_OBJ)
	$(CXX) $(HOST_FLAGS) -o $@ $(filter-out host_download.cpp,$(HOST_SOURCES)) ../source/config.cpp live_server.cpp \
		$(YYJSON_OBJ) $(CURL_LIBS)

PAIRING_SOURCES := ../source/account.cpp ../source/account_store.cpp ../source/pairing.cpp ../source/server_url.cpp \
                   ../source/api.cpp ../source/api_json.cpp ../source/rom_detail_json.cpp ../source/json.cpp \
                   ../source/http_common.cpp ../source/http_headers.cpp host_pairing.cpp logger_stub.cpp
host_pairing: $(PAIRING_SOURCES) $(HOST_HEADERS) $(YYJSON_OBJ)
	$(CXX) $(HOST_FLAGS) -o $@ $(PAIRING_SOURCES) $(YYJSON_OBJ) $(CURL_LIBS)

integration-pairing: host_pairing
	python3 integration_pairing.py ./host_pairing

SAVE_SOURCES := ../source/save_sync_job.cpp ../source/save_sync.cpp ../source/save_files.cpp ../source/save_api.cpp \
                ../source/json.cpp ../source/http_common.cpp ../source/http_headers.cpp ../source/server_url.cpp ../source/filesystem.cpp \
                host_save_sync.cpp logger_stub.cpp
host_save_sync: $(SAVE_SOURCES) $(HOST_HEADERS) $(YYJSON_OBJ) $(OBJDIR)/app/md5.o
	$(CXX) $(HOST_FLAGS) -o $@ $(SAVE_SOURCES) $(YYJSON_OBJ) $(OBJDIR)/app/md5.o $(CURL_LIBS)

integration-saves: host_save_sync
	python3 integration_save_sync.py ./host_save_sync
