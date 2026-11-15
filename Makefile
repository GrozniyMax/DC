.PHONY: build run run_p test clean

build:
	docker build -t pa1 .

run:
	docker run --rm -it pa1 -p 3

run_p:
	docker build -t pa1 . && docker run --rm -it pa1 -p $(p)

test: build
	docker run --rm --network none --entrypoint python3 pa1 tests/test_pa1.py

clean:
	docker rmi pa1 2>/dev/null || true
