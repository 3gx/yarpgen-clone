# Entry points. Everything runs inside the container (AGENTS.md, rule 6).
# Run from the host:  make image build test
IMAGE   ?= yarpgen-fable:2026-12-23
JOBS    ?= 8
MINUTES ?= 10
OUT     ?= out/campaign
CONFIG  ?= configs/default.json
RUN      = YARPGEN_IMAGE=$(IMAGE) YARPGEN_CPUS=$(JOBS) docker/run.sh

.PHONY: image refresh build test campaign summary counters coverage seeded report shell

image:            ## build the container from packaged compilers
	docker build -t $(IMAGE) docker/

refresh:          ## new image with today's compiler packages, under a dated tag
	docker build --no-cache --pull -t yarpgen-fable:$$(date +%Y-%m-%d) docker/
	@echo "use it with: make <target> IMAGE=yarpgen-fable:$$(date +%Y-%m-%d)"

build:            ## build the generator and its tests
	$(RUN) sh -c 'cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null && ninja -C build'

test: build       ## rewrite-rule check plus an 80-test differential self-test
	$(RUN) sh -c './build/test_rewrites && python3 harness/campaign.py run --tests 80 --minutes 5 --jobs $(JOBS) --out /tmp/selftest --require-clean >/dev/null && echo "self-test: 80 tests, all ok"'

# Do not run `make campaign` while another campaign is running: it rebuilds
# build/yarpgen, which a running campaign is using.
campaign: build   ## run or extend a campaign: make campaign MINUTES=60 JOBS=8
	$(RUN) python3 harness/campaign.py run --config $(CONFIG) --minutes $(MINUTES) --jobs $(JOBS) --out $(OUT)

summary:          ## print the summary of a campaign
	$(RUN) python3 harness/campaign.py summary --config $(CONFIG) --out $(OUT)

coverage: build   ## coverage approximation of both packaged compilers (valgrind)
	$(RUN) sh -c 'python3 harness/coverage.py run --compiler clang --tests 24 --jobs $(JOBS) --out out/coverage && python3 harness/coverage.py run --compiler gcc --tests 24 --jobs $(JOBS) --out out/coverage'

report:           ## regenerate reports/metrics.md from the results in out/
	$(RUN) python3 harness/report.py --campaign out/campaign --campaign out/campaign2 --campaign out/campaign-cxx --counters out/counters --coverage out/coverage -o reports/metrics.md

counters: build   ## optimization counters with and without policies, both compilers
	$(RUN) sh -c 'python3 harness/counters.py run --compiler gcc --jobs $(JOBS) --out out/counters && python3 harness/counters.py run --compiler clang --jobs $(JOBS) --out out/counters'

seeded: build     ## find failures of the deliberately broken compilers
	$(RUN) python3 harness/campaign.py run --config configs/seeded.json --tests 60 --minutes 5 --jobs $(JOBS) --out out/seeded

shell:            ## interactive shell in the container
	docker run --rm -it --cpus=$(JOBS) -v "$(CURDIR)":/work -w /work $(IMAGE) bash
