# Entry points. Everything runs inside the container (AGENTS.md, rule 6).
# Run from the host:  make image build test
IMAGE   ?= yarpgen-fable:2026-12-23
JOBS    ?= 8
MINUTES ?= 10
OUT     ?= out/campaign
RUN      = YARPGEN_IMAGE=$(IMAGE) YARPGEN_CPUS=$(JOBS) docker/run.sh

.PHONY: image build test campaign summary counters seeded shell

image:            ## build the container from packaged compilers
	docker build -t $(IMAGE) docker/

build:            ## build the generator and its tests
	$(RUN) sh -c 'cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null && ninja -C build'

test: build       ## rewrite-rule check plus an 80-test differential self-test
	$(RUN) sh -c './build/test_rewrites && python3 harness/campaign.py run --tests 80 --minutes 5 --jobs $(JOBS) --out /tmp/selftest --require-clean >/dev/null && echo "self-test: 80 tests, all ok"'

campaign: build   ## run or extend a campaign: make campaign MINUTES=60 JOBS=8
	$(RUN) python3 harness/campaign.py run --minutes $(MINUTES) --jobs $(JOBS) --out $(OUT)

summary:          ## print the summary of a campaign
	$(RUN) python3 harness/campaign.py summary --out $(OUT)

counters: build   ## optimization counters with and without policies, both compilers
	$(RUN) sh -c 'python3 harness/counters.py run --compiler gcc --jobs $(JOBS) --out out/counters && python3 harness/counters.py run --compiler clang --jobs $(JOBS) --out out/counters'

seeded: build     ## find failures of the deliberately broken compilers
	$(RUN) python3 harness/campaign.py run --config configs/seeded.json --tests 60 --minutes 5 --jobs $(JOBS) --out out/seeded

shell:            ## interactive shell in the container
	docker run --rm -it --cpus=$(JOBS) -v "$(CURDIR)":/work -w /work $(IMAGE) bash
