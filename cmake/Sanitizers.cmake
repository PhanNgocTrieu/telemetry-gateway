# Applied globally, so every object linked into a test is instrumented.
if(ENABLE_ASAN AND ENABLE_TSAN)
  message(FATAL_ERROR "ENABLE_ASAN and ENABLE_TSAN cannot be combined. Use separate build folders.")
endif()

if(ENABLE_ASAN)
  # Without -fno-sanitize-recover, undefined behaviour is printed but tests still pass.
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

if(ENABLE_TSAN)
  add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
  add_link_options(-fsanitize=thread)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    # TSan does not model atomic_thread_fence. The ring payload is atomic, so
    # the test stays useful; see README section 9.
    add_compile_options(-Wno-error=tsan)
  endif()
endif()
