project('nlohmann_json', 'cpp', version: '3.11.3')

nlohmann_json_dep = declare_dependency(
  include_directories: include_directories('include'),
)

meson.override_dependency('nlohmann_json', nlohmann_json_dep)
