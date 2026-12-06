PLATFORM := linux/amd64
LAB ?= pa4
BASE_IMAGE ?= ubuntu:22.04
.PHONY: build run test tar check-tar
build:
	docker build --platform $(PLATFORM) --build-arg BASE_IMAGE=$(BASE_IMAGE) --build-arg LAB=$(LAB) -t dc-$(LAB) .
run: build
	docker run --rm --platform $(PLATFORM) dc-$(LAB) -p $(or $(p),3) $(args)
test: build
	docker run --rm --platform $(PLATFORM) --entrypoint ./tests/test_ipc_pa4 dc-$(LAB)
	docker run --rm --platform $(PLATFORM) --entrypoint ./tests/$(if $(filter pa4,$(LAB)),test_lamport,test_mutex) dc-$(LAB)
	docker run --rm --platform $(PLATFORM) --entrypoint python3 dc-$(LAB) tests/test_$(LAB).py
tar:
	mkdir -p build/$(LAB)
	cp src/lab/$(LAB).c src/lab/ipc.c src/lab/io.h src/starter/common.h src/starter/ipc.h src/starter/pa2345.h src/starter/libruntime.so build/$(LAB)/
	tar -czf $(LAB).tar.gz -C build $(LAB)
check-tar: build tar
	docker run --rm --platform $(PLATFORM) -v "$(CURDIR)/$(LAB).tar.gz:/submission.tar.gz:ro" --entrypoint sh dc-$(LAB) -c 'mkdir /tmp/submission && tar -xzf /submission.tar.gz -C /tmp/submission && cd /tmp/submission/$(LAB) && clang -std=c99 -Wall -pedantic *.c -L. -lruntime 2>/tmp/compile.log && cat /tmp/compile.log && test ! -s /tmp/compile.log && cp a.out /app/$(LAB) && LD_LIBRARY_PATH=$$PWD python3 /app/tests/test_$(LAB).py'
