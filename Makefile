# Convenience wrappers around the Docker build/run/pack workflow.
# Everything is compiled and executed inside the container.

.PHONY: build run_p tar test clean

# The assignment targets x86-64 Linux and the provided libruntime.so is x86-64,
# so the container must be built/run for linux/amd64 (emulated on Apple Silicon).
PLATFORM := linux/amd64

# Build the Docker image.
build:
	docker build --platform $(PLATFORM) -t pa2 .

# Build and run with a given account set, e.g. `make run_p p=3 bal="10 20 30"`.
run_p:
	docker build --platform $(PLATFORM) -t pa2 . && docker run --rm --platform $(PLATFORM) -it pa2 -p $(p) $(bal)

# Assemble the pa2.tar.gz submission archive: a single pa2/ dir with all .c/.h
# and libruntime.so at the root. bank_robbery.c is excluded because the grader
# supplies its own copy.
tar:
	rm -rf build && mkdir -p build/pa2 && \
	cp src/lab/pa2.c src/lab/ipc.c src/lab/io.h build/pa2/ && \
	cp src/starter/common.h src/starter/ipc.h src/starter/banking.h src/starter/pa2345.h src/starter/libruntime.so build/pa2/ && \
	tar -czf build/pa2.tar.gz -C build pa2 && \
	rm -rf build/pa2 && \
	echo "Created build/pa2.tar.gz"

# Run the auto test suite (strict build + functional + negative cases).
test:
	bash test/run_tests.sh

# Remove the built image and build artifacts.
clean:
	docker rmi pa2 2>/dev/null || true
	rm -rf build