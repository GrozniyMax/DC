# Сборка и запуск выполняются исключительно внутри Docker-контейнера.
# Окружение соответствует условию: Linux с clang, сборка через
# `clang -std=c99 -Wall -pedantic`, предупреждения недопустимы.
#
# В репозитории реализация (src/lab) и немодифицированные стартовые заголовки
# (src/starter) разнесены по разным каталогам; эта сборка копирует дерево src
# в образ и компилирует всё вместе.
FROM ubuntu:22.04

RUN apt-get update \
    && apt-get install -y --no-install-recommends clang \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app

# Копируются только исходники/заголовки из src (lab -> /app/lab, starter -> /app/starter).
COPY src /app

# Сборка теми же строгими флагами, что и в задании (предупреждения недопустимы),
# стартовые заголовки подключаются через -Istarter; получается бинарник `pa1`.
RUN clang -std=c99 -Wall -pedantic -Istarter lab/ipc.c lab/pa1.c -o pa1

ENTRYPOINT ["./pa1"]
