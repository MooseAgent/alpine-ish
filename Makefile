# Shortcuts for the scripts. VERSION: latest, v3.25 or 3.25.0
VERSION ?= latest

image:            ## build out/<version>/ (Docker)
	scripts/build-image.sh $(VERSION)
ish:              ## build the iSH CLI used by the tests
	scripts/build-ish.sh
test-smoke:       ## unit tests + smoke suites in iSH
	scripts/test.sh smoke $$(ls -d out/*/ | tail -n1 | xargs basename)
test-full:        ## unit tests + all suites in iSH
	scripts/test.sh full $$(ls -d out/*/ | tail -n1 | xargs basename)
sweep:            ## start every program of tests/packages-sweep.txt, iSH vs native
	scripts/sweep.sh $$(ls -d out/*/ | tail -n1 | xargs basename)
compat:           ## build patch-libc alone (Docker), into compat/
	docker run --rm --platform linux/386 -v $(CURDIR)/compat:/src $$(. scripts/lib.sh; builder_image $$(latest_version)) sh /src/build.sh /src
clean:
	rm -rf out .cache
	$(MAKE) -C compat clean
help:
	@grep -E '^[a-z-]+:.*##' Makefile | sed 's/:.*##/\t/'
.PHONY: image ish test-smoke test-full sweep compat clean help
