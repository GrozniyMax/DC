.PHONY: build run run_p clean

build:
	docker build -t pa1 .

run:
	docker run --rm -it pa1 -p 3

run_p:
	docker build -t pa1 . && docker run --rm -it pa1 -p $(p)

clean:
	docker rmi pa1 2>/dev/null || true
