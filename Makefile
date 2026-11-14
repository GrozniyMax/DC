# Convenience wrappers around the Docker build/run workflow.
# Everything is built and executed inside the container.

.PHONY: build run run_p clean

# Build the Docker image.
build:
	docker build -t pa1 .

# Run with a default of 3 child processes (interactive).
run:
	docker run --rm -it pa1 -p 3

# Build and run with a given number of children, e.g. `make run_p p=5`.
run_p:
	docker build -t pa1 . && docker run --rm -it pa1 -p $(p)

# Remove the built image.
clean:
	docker rmi pa1 2>/dev/null || true
