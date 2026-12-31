# Host unit tests of the gateway's security-critical logic (run on Linux with g++, not on the
# ESP32). Needs mbedTLS: sudo apt-get install libmbedtls-dev g++ make
#
#   make -C 868Receiver/test_host            build and run all tests (unit and fuzz)
#   make -C 868Receiver/test_host run T=kdf  only the tests whose name contains "kdf"
#   make -C 868Receiver/test_host fuzz       only the fuzz/property tests (fuzz_*.cpp)
#   HOST_TEST_VERBOSE=1 make ...             also show the firmware's Serial output
#   FUZZ_SCALE=50 FUZZ_SEED=7 make ... fuzz  50 times the fuzz iterations, other seeds
#
# Two binaries, one runner (test_main.cpp): gateway_tests (test_*.cpp, with a stand-in for the
# image receiver) and fuzz_tests (fuzz_*.cpp, with the real image receiver, jpeg_splice.cpp and an
# MQTT recorder). Sanitizer reports abort the run (-fno-sanitize-recover).
#
# Another mbedTLS: make MBEDTLS_CFLAGS=-I<dir>/include MBEDTLS_LIBS="-L<dir> -lmbedcrypto"

CXX            ?= g++
SANITIZE       ?= -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
CXXFLAGS       ?= -std=gnu++17 -O1 -g -Wall -Wextra
MBEDTLS_CFLAGS ?=
MBEDTLS_LIBS   ?= -lmbedcrypto

SRC_DIR  := ../src
LIB_DIR  := ../lib
GWS_DIR  := $(LIB_DIR)/GuardedWebServer/src
BUILD    := build
CPPFLAGS := -DHOST_TEST -Istubs -I$(SRC_DIR) -I$(GWS_DIR) -I. $(MBEDTLS_CFLAGS)

# test_mqtt.cpp includes src/mqtt_manager.cpp itself (against stubs/WiFi.h, stubs/PubSubClient.h),
# test_radio_task.cpp includes src/radio_task.cpp (against stubs/host_radio.cpp: SPI, two simulated
# CC1101, FreeRTOS), test_web_portal.cpp includes src/web_portal.cpp and test_rx_dispatch.cpp includes
# src/main.cpp: none of the four is listed here.
# The GuardedWebServer library is built unchanged for test_guarded_web_server.cpp and test_web_portal.cpp.
COMMON       := test_main.cpp stubs/host_stubs.cpp stubs/host_net.cpp $(SRC_DIR)/crypto.cpp $(SRC_DIR)/downlink.cpp \
                $(SRC_DIR)/picture_token.cpp $(SRC_DIR)/duty_cycle.cpp $(SRC_DIR)/gateway_diag.cpp
UNIT_SOURCES := $(COMMON) test_crypto.cpp test_portal_util.cpp test_config.cpp test_downlink.cpp \
                test_picture_token.cpp test_duty_cycle.cpp test_ota_image.cpp test_ha_discovery.cpp \
                test_sniff.cpp test_smoke.cpp test_poll_answer.cpp test_mqtt.cpp test_guarded_web_server.cpp \
                test_radio_task.cpp test_web_portal.cpp test_rx_frame.cpp test_rx_dispatch.cpp \
                test_sensor_registry.cpp test_serial_cli.cpp test_alarm_engine.cpp test_e2e_crypto.cpp \
                test_cloud_protocol.cpp test_net_policy.cpp test_ups_policy.cpp \
                test_tamper_policy.cpp test_status_led.cpp \
                stubs/host_radio.cpp \
                $(SRC_DIR)/config_manager.cpp $(SRC_DIR)/ha_discovery.cpp $(SRC_DIR)/alarm_engine.cpp \
                $(SRC_DIR)/e2e_crypto.cpp $(SRC_DIR)/cloud_protocol.cpp $(SRC_DIR)/cloud_client.cpp \
                $(GWS_DIR)/GuardedWebServer.cpp
FUZZ_SOURCES := $(COMMON) fuzz_jpeg_splice.cpp fuzz_image_receiver.cpp fuzz_crypto.cpp \
                stubs/host_mqtt.cpp $(SRC_DIR)/image_receiver.cpp $(SRC_DIR)/jpeg_splice.cpp

objs = $(patsubst %.cpp,$(BUILD)/%.o,$(subst ../lib/GuardedWebServer/src/,lib/gws/,$(subst ../src/,src/,$(1))))
UNIT_OBJECTS := $(call objs,$(UNIT_SOURCES))
FUZZ_OBJECTS := $(call objs,$(FUZZ_SOURCES))
DEPS         := $(sort $(UNIT_OBJECTS:.o=.d) $(FUZZ_OBJECTS:.o=.d))

# The runner exits with 77 when no test matches T: only an error if neither binary has one.
.PHONY: all run fuzz clean
all: run

run: $(BUILD)/gateway_tests $(BUILD)/fuzz_tests
	@a=0; ./$(BUILD)/gateway_tests $(T) || a=$$?; \
	 b=0; ./$(BUILD)/fuzz_tests $(T) || b=$$?; \
	 if { [ $$a -ne 0 ] && [ $$a -ne 77 ]; } || { [ $$b -ne 0 ] && [ $$b -ne 77 ]; } || \
	    { [ $$a -eq 77 ] && [ $$b -eq 77 ]; }; then echo "HOST TESTS FAILED"; exit 1; fi

fuzz: $(BUILD)/fuzz_tests
	./$(BUILD)/fuzz_tests $(T)

$(BUILD)/gateway_tests: $(UNIT_OBJECTS)
	$(CXX) $(SANITIZE) -o $@ $^ $(MBEDTLS_LIBS)

$(BUILD)/fuzz_tests: $(FUZZ_OBJECTS)
	$(CXX) $(SANITIZE) -o $@ $^ $(MBEDTLS_LIBS)

$(BUILD)/src/%.o: $(SRC_DIR)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(SANITIZE) -MMD -MP -c -o $@ $<

$(BUILD)/lib/gws/%.o: $(GWS_DIR)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(SANITIZE) -MMD -MP -c -o $@ $<

$(BUILD)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(SANITIZE) -MMD -MP -c -o $@ $<

clean:
	rm -rf $(BUILD)

-include $(DEPS)
