include_guard(GLOBAL)

# A main.cpp owns the sources below its directory, stopping at nested main.cpp
# directories. Sources without an owning main.cpp are standalone executables.
# bench/common is reserved for reusable support and never creates executables.
function(doppio_add_benchmarks source_dir)
  file(GLOB_RECURSE benchmark_sources CONFIGURE_DEPENDS "${source_dir}/*.cpp")
  list(FILTER benchmark_sources EXCLUDE REGEX "^${source_dir}/common/")

  set(main_directories)
  foreach(source IN LISTS benchmark_sources)
    cmake_path(GET source FILENAME filename)
    if(filename STREQUAL "main.cpp")
      cmake_path(GET source PARENT_PATH main_directory)
      list(APPEND main_directories "${main_directory}")
    endif()
  endforeach()

  set(groups)
  foreach(source IN LISTS benchmark_sources)
    set(owner "${source}")
    cmake_path(GET source PARENT_PATH candidate)
    while(TRUE)
      if(candidate IN_LIST main_directories)
        set(owner "${candidate}/main.cpp")
        break()
      endif()
      if(candidate STREQUAL source_dir)
        break()
      endif()
      cmake_path(GET candidate PARENT_PATH candidate)
    endwhile()

    string(SHA256 group "${owner}")
    if(NOT group IN_LIST groups)
      list(APPEND groups "${group}")
      set(owner_${group} "${owner}")
    endif()
    list(APPEND sources_${group} "${source}")
  endforeach()

  foreach(group IN LISTS groups)
    set(owner "${owner_${group}}")
    cmake_path(GET owner FILENAME filename)
    cmake_path(GET owner PARENT_PATH owner_directory)
    set(output_directory "${owner_directory}")
    if(filename STREQUAL "main.cpp")
      cmake_path(GET owner_directory FILENAME target_name)
      # A leaf directory becomes an executable at the same relative path.
      # An ancestor main keeps its own directory so nested outputs can coexist.
      set(has_nested_main FALSE)
      foreach(main_directory IN LISTS main_directories)
        cmake_path(IS_PREFIX owner_directory "${main_directory}" NORMALIZE is_descendant)
        if(is_descendant AND NOT main_directory STREQUAL owner_directory)
          set(has_nested_main TRUE)
          break()
        endif()
      endforeach()
      if(NOT has_nested_main AND NOT owner_directory STREQUAL source_dir)
        cmake_path(GET owner_directory PARENT_PATH output_directory)
      endif()
    else()
      cmake_path(GET owner STEM LAST_ONLY target_name)
    endif()

    if(TARGET "${target_name}")
      message(FATAL_ERROR
        "Benchmark '${owner}' produces target '${target_name}', which already exists. "
        "Use unique benchmark directory/file names.")
    endif()

    file(RELATIVE_PATH output_relative "${source_dir}" "${output_directory}")
    add_executable("${target_name}" ${sources_${group}})
    target_link_libraries("${target_name}" PRIVATE Threads::Threads)
    target_include_directories("${target_name}" PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}")
    set_target_properties("${target_name}" PROPERTIES
      RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bench/${output_relative}"
    )
  endforeach()
endfunction()
