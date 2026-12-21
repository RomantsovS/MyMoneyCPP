# mymoney_importer: import from the old 1C app's backup (ADR-0026), pure C++23.

add_library(mymoney_importer STATIC
  catalogue_import.cpp
  catalogue_import.h
  catalogue_plan.cpp
  catalogue_plan.h
  document_import.cpp
  document_import.h
  document_plan.cpp
  document_plan.h
  import_report.cpp
  import_report.h
  import_service.cpp
  import_service.h
  one_c_backup.cpp
  one_c_backup.h
  register_check.cpp
  register_check.h
  xml_reader.cpp
  xml_reader.h
)
add_library(mymoney::importer ALIAS mymoney_importer)

target_link_libraries(mymoney_importer PUBLIC mymoney::core)

mymoney_target_defaults(mymoney_importer)
