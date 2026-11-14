# Convenience wrappers around the Docker build/run/pack workflow.
# Everything is compiled and executed inside the container.

.PHONY: build run_p tar clean

# The assignment targets x86-64 Linux and the provided libruntime.so is x86-64,
# so the container must be built/run for linux/amd64 (emulated on Apple Silicon).
PLATFORM := linux/amd64

# Build the Docker image.
build:
	docker build --platform $(PLATFORM) -t pa3 .

# Build and run with a given account set, e.g. `make run_p p=3 bal="10 20 30"`.
run_p:
	docker build --platform $(PLATFORM) -t pa3 . && docker run --rm --platform $(PLATFORM) -it pa3 -p $(p) $(bal)

# Assemble the pa3.tar.gz submission archive: a single pa3/ dir with all .c/.h
# and libruntime.so at the root. bank_robbery.c is excluded because the grader
# supplies its own copy.
tar:
	rm -rf build && mkdir -p build/pa3 && \
	cp src/lab/pa3.c src/lab/ipc.c src/lab/io.h build/pa3/ && \
	cp src/starter/common.h src/starter/ipc.h src/starter/banking.h src/starter/pa2345.h src/starter/libruntime.so build/pa3/ && \
	COPYFILE_DISABLE=1 tar --no-xattrs -czf build/pa3.tar.gz -C build pa3 && \
	rm -rf build/pa3 && \
	echo "Created build/pa3.tar.gz"

# Remove the built image and build artifacts.
clean:
	docker rmi pa3 2>/dev/null || true
	rm -rf build