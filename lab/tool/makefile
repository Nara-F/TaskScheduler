MK_DIR := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
BUILD_DIR := $(MK_DIR)../../build/lab_revs
INCLUDE_DIR := $(BUILD_DIR)/A_map/src/include

test: $(MK_DIR)bench_driver.cpp $(BUILD_DIR)/A_map/build/libtask_scheduler.a
	clang++ -Wall -Wextra -g -O1 -std=c++17 \
	-fno-omit-frame-pointer \
	-fsanitize=address,undefined \
	-I$(INCLUDE_DIR) -pthread \
	$^ -o $@
