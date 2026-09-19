# Build and run happen exclusively inside this Docker container.
# Environment matches the assignment: Linux, strict
# `clang -std=c99 -Wall -pedantic` (warnings are not tolerated).
#
# The implementation (src/lab) and the unmodified starter files (src/starter)
# live in separate directories; this image assembles them together and links
# against the provided libruntime.so (get_physical_time, print_history, ...).
FROM ubuntu:22.04

RUN apt-get update \
    && apt-get install -y --no-install-recommends clang \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app

# Copy sources/headers only (lab -> /app/lab, starter -> /app/starter).
COPY src /app

# Starter headers are found via -Istarter; libruntime.so sits in starter/ so
# -Lstarter -lruntime links against it. Same strict flags as the assignment.
RUN clang -std=c99 -Wall -pedantic -Istarter lab/ipc.c lab/pa2.c starter/bank_robbery.c -Lstarter -lruntime -o pa2

# get_physical_time()/print_history() come from libruntime.so.
ENV LD_LIBRARY_PATH=/app/starter \
    LD_PRELOAD=/app/starter/libruntime.so

ENTRYPOINT ["./pa2"]