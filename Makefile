CXX ?= c++
OUT ?= build
IMAGE ?= traffic-monitor:1.2.1

# Make splits target names before the shell can interpret quotes.
empty :=
space := $(empty) $(empty)
out_path := $(subst $(space),\$(space),$(OUT))

.PHONY: collector forward api check
collector: $(out_path)/collector

$(out_path)/collector: src/collector.cpp
	mkdir -p "$(OUT)"
	$(CXX) -std=c++20 -O3 -flto -DNDEBUG -Wall -Wextra -fblocks -framework CoreFoundation -lcurl "$<" -o "$@"

forward: $(out_path)/forward

$(out_path)/forward: macos/forward.cpp
	mkdir -p "$(OUT)"
	$(CXX) -std=c++20 -O3 -flto -DNDEBUG -Wall -Wextra "$<" -o "$@"

api:
	docker build -t "$(IMAGE)" .

check: collector forward api
	python3 -B tests/shortcut.py
	python3 -B tests/collector.py "$(OUT)/collector"
	python3 -B tests/forward.py "$(OUT)/forward"
	python3 -B tests/integration.py "$(IMAGE)"
