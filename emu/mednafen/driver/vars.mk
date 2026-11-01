# Prints what the generated src/Makefile links mednafen from, for build.sh.
include Makefile
print-objs:
	@echo $(mednafen_OBJECTS)
print-ldadd:
	@echo $(mednafen_LDADD)
print-cxx:
	@echo $(CXX) $(DEFS) $(DEFAULT_INCLUDES) $(INCLUDES) $(AM_CPPFLAGS) $(CPPFLAGS) $(AM_CXXFLAGS) $(CXXFLAGS)
print-ld:
	@echo $(CXX) $(AM_CXXFLAGS) $(CXXFLAGS) $(AM_LDFLAGS) $(LDFLAGS)
