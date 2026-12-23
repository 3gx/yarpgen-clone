Reimplement the YARPGen project based on whitepapers available in the repo. You are not allowed to look for implemented project, must be implemented from scratch following the paper:

The re-implementation success criteria:
• Whitepapaers are analyzed, the knowledge is distilled to the AGENTS.md and skill required for the future repo maintenance development, and experimentation.
• repo contains working YAPRGen, that is easy to configure, run and deploy.
• focus on key properties of the project that make it valuable - undefined behavior free test generation (so there are no false positives, all detected problems are real compiler bugs) and diversity of generate tests - so compiler is well covered in terms on the number of applied transformation and triggered optimizations. Have a report and metrics on how successful you are on both fronts.
• the targets that we are interested to test are top of the trunk gcc and llvm on Linux. All experiments should be in well controlled environment, so they need to run in the container (docker or any other container that fit well host platform). Build the standard scripts to build and test these compilers locally in the docker.
• evaluation of YAPRGen is done and demonstrates good coverage of intended compiler areas (specific class of on optimization enabled by standard -O2/-O3 and flags that tune for available hardware) through coverage metrics (see the whitepapers for evaluation methodology) and trial bug-hunting campaign is completed
• bug reduction scripts are part of deploy scripts. Note that test case reduction scripts must use all available means to monitor that during the reduction the program stays UB-free (otherwise the reduction is pointless). Use UB sanitizer and other sanitizers that might be relevant to watch that.
While you go, keep committing the changes in small reviewable chunks, so you or a human being will be able to make sense of progress and implementation path.
You run on pretty powerful machine - use it to run bug finding campaigns and analyze the results.
