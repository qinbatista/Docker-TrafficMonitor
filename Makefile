CXX ?= c++
OUT ?= build
IMAGE ?= traffic-monitor:1.2.1

.PHONY: collector forward api check
collector: $(OUT)/collector

$(OUT)/collector: src/collector.cpp
	mkdir -p "$(OUT)"
	$(CXX) -std=c++20 -O3 -flto -DNDEBUG -Wall -Wextra -fblocks -framework CoreFoundation -lcurl "$<" -o "$@"

forward: $(OUT)/forward

$(OUT)/forward: macos/forward.cpp
	mkdir -p "$(OUT)"
	$(CXX) -std=c++20 -O3 -flto -DNDEBUG -Wall -Wextra "$<" -o "$@"

api:
	docker build -t "$(IMAGE)" .

check: collector api
	python3 -B tests/shortcut.py
	python3 -B tests/collector.py "$(OUT)/collector"
	python3 -B tests/integration.py "$(IMAGE)"
