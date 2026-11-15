FROM ubuntu:22.04

RUN apt-get update \
    && apt-get install -y --no-install-recommends clang python3 \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app

COPY src /app

RUN clang -std=c99 -Wall -pedantic -Istarter lab/ipc.c lab/pa1.c -o pa1

COPY tests /app/tests

ENTRYPOINT ["./pa1"]
