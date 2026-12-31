@page libraries Libraries

This is the list of all libraries, whose internal dependencies are documented at [Dependencies](@ref page_dependencies):

Library                                     | Description                                   | Header LOC | Source LOC | Standalone LOC
:-------------------------------------------|:----------------------------------------------|-----------:|-----------:|---------------:
@subpage library_async                  | @copybrief library_async                  | 2131 | 6372 | 24153
@subpage library_async_fibers           | @copybrief library_async_fibers           | 209 | 790 | 37965
@subpage library_async_streams          | @copybrief library_async_streams          | 1226 | 1862 | 4288
@subpage library_await                  | @copybrief library_await                  | 1316 | 3265 | 29610
@subpage library_containers             | @copybrief library_containers             | 1007 | 3 | 4611
@subpage library_containers_reflection  | @copybrief library_containers_reflection  | 231 | 0 | 5796
@subpage library_cryptography           | @copybrief library_cryptography           | 1062 | 2912 | 4307
@subpage library_fibers                 | @copybrief library_fibers                 | 1671 | 9102 | 11940
@subpage library_file                   | @copybrief library_file                   | 539 | 1819 | 4061
@subpage library_file_system            | @copybrief library_file_system            | 494 | 2164 | 4283
@subpage library_file_system_iterator   | @copybrief library_file_system_iterator   | 247 | 490 | 2593
@subpage library_file_system_watcher    | @copybrief library_file_system_watcher    | 2036 | 2897 | 6622
@subpage library_foundation             | @copybrief library_foundation             | 27 | 66 | 1922
@subpage library_hashing                | @copybrief library_hashing                | 101 | 548 | 1076
@subpage library_http                   | @copybrief library_http                   | 2569 | 8659 | 41059
@subpage library_http_client            | @copybrief library_http_client            | 1748 | 5068 | 7937
@subpage library_https                  | @copybrief library_https                  | 831 | 1366 | 57131
@subpage library_json                   | @copybrief library_json                   | 2076 | 910 | 3851
@subpage library_memory                 | @copybrief library_memory                 | 554 | 1058 | 2857
@subpage library_plugin                 | @copybrief library_plugin                 | 1304 | 1537 | 12330
@subpage library_process                | @copybrief library_process                | 588 | 1226 | 7824
@subpage library_reflection             | @copybrief library_reflection             | 616 | 0 | 934
@subpage library_serial_port            | @copybrief library_serial_port            | 230 | 634 | 5972
@subpage library_serialization_binary   | @copybrief library_serialization_binary   | 593 | 0 | 2019
@subpage library_serialization_text     | @copybrief library_serialization_text     | 632 | 473 | 2881
@subpage library_socket                 | @copybrief library_socket                 | 552 | 1558 | 3460
@subpage library_strings                | @copybrief library_strings                | 1114 | 3288 | 5868
@subpage library_testing                | @copybrief library_testing                | 176 | 814 | 2780
@subpage library_threading              | @copybrief library_threading              | 566 | 974 | 2675
@subpage library_time                   | @copybrief library_time                   | 140 | 455 | 921
@subpage library_tls                    | @copybrief library_tls                    | 1338 | 10462 | 41760
Common source fragments                    | Shared source fragments, not a library       | 1923 | 676 | -

LOC metric                         | Header | Source | Sum
:-----------------------------------|-------:|-------:|----:
Library source                      | 27924 | 70772 | 98696
Common source fragments             | 1923 | 676 | 2599

All LOC counts in the tables above exclude comments.






















![Dependency Graph](https://pagghiu.github.io/images/dependencies/SaneCppLibrariesDependencies.svg)

Some libraries have [C Bindings](@ref group_c_bindings):

Library                                     | Description
:-------------------------------------------|:-----------------------------------------------
@ref group_sc_hashing                       | @copybrief group_sc_hashing
