ARG BASE_IMAGE=ubuntu:22.04
FROM ${BASE_IMAGE}
RUN if ! command -v clang >/dev/null || ! command -v python3 >/dev/null; then apt-get update \
    && apt-get install -y --no-install-recommends clang python3 \
    && rm -rf /var/lib/apt/lists/*; fi
WORKDIR /app
COPY src /app
ARG LAB=pa5
RUN clang -std=c99 -Wall -Wextra -Werror -pedantic -Istarter lab/ipc.c lab/${LAB}.c -Lstarter -lruntime -o ${LAB}
ENV LAB=${LAB}
ENV LD_LIBRARY_PATH=/app/starter
COPY tests /app/tests
RUN clang -std=c99 -Wall -Wextra -Werror -pedantic -shared -fPIC tests/print_probe.c -o tests/print_probe.so
RUN clang -std=c99 -Wall -Wextra -Werror -pedantic -Istarter -Ilab tests/test_mutex.c lab/ipc.c -Wl,--wrap=send,--wrap=receive_any -Lstarter -lruntime -o tests/test_mutex
RUN clang -std=c99 -Wall -Wextra -Werror -pedantic -Istarter -Ilab tests/test_lamport.c lab/ipc.c -Wl,--wrap=send,--wrap=receive_any -Lstarter -lruntime -o tests/test_lamport
RUN clang -std=c99 -Wall -Wextra -Werror -pedantic -Istarter -Ilab tests/test_ipc_pa4.c lab/ipc.c -o tests/test_ipc_pa4
ENTRYPOINT ["sh", "-c", "exec ./\"$LAB\" \"$@\"", "--"]
