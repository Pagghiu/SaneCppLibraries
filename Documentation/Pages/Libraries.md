@page libraries Libraries

This is the list of all libraries, whose internal dependencies are documented at [Dependencies](@ref page_dependencies):

Library                                     | Description                                   | Header LOC | Source LOC | Standalone LOC
:-------------------------------------------|:----------------------------------------------|-----------:|-----------:|---------------:
@subpage library_async                  | @copybrief library_async                  | 2131 | 6369 | 23877
@subpage library_async_fibers           | @copybrief library_async_fibers           | 208 | 775 | 37673
@subpage library_async_streams          | @copybrief library_async_streams          | 1219 | 1862 | 4279
@subpage library_await                  | @copybrief library_await                  | 1316 | 3265 | 29332
@subpage library_containers             | @copybrief library_containers             | 1007 | 3 | 4607
@subpage library_containers_reflection  | @copybrief library_containers_reflection  | 231 | 0 | 5792
@subpage library_cryptography           | @copybrief library_cryptography           | 1064 | 2910 | 4307
@subpage library_fibers                 | @copybrief library_fibers                 | 1671 | 9106 | 11942
@subpage library_file                   | @copybrief library_file                   | 496 | 1680 | 3879
@subpage library_file_system            | @copybrief library_file_system            | 494 | 2132 | 4251
@subpage library_file_system_iterator   | @copybrief library_file_system_iterator   | 247 | 488 | 2589
@subpage library_file_system_watcher    | @copybrief library_file_system_watcher    | 2036 | 2897 | 6620
@subpage library_foundation             | @copybrief library_foundation             | 27 | 66 | 1920
@subpage library_hashing                | @copybrief library_hashing                | 101 | 548 | 1076
@subpage library_http                   | @copybrief library_http                   | 2550 | 8521 | 40615
@subpage library_http_client            | @copybrief library_http_client            | 1718 | 5095 | 7934
@subpage library_json                   | @copybrief library_json                   | 0 | 0 | 0
@subpage library_memory                 | @copybrief library_memory                 | 554 | 1058 | 2855
@subpage library_plugin                 | @copybrief library_plugin                 | 1303 | 1537 | 12113
@subpage library_process                | @copybrief library_process                | 585 | 1199 | 7610
@subpage library_reflection             | @copybrief library_reflection             | 616 | 0 | 934
@subpage library_serial_port            | @copybrief library_serial_port            | 230 | 634 | 5790
@subpage library_serialization_binary   | @copybrief library_serialization_binary   | 593 | 0 | 2019
@subpage library_serialization_text     | @copybrief library_serialization_text     | 632 | 473 | 2881
@subpage library_socket                 | @copybrief library_socket                 | 552 | 1505 | 3405
@subpage library_strings                | @copybrief library_strings                | 1094 | 3132 | 5690
@subpage library_testing                | @copybrief library_testing                | 176 | 810 | 2774
@subpage library_threading              | @copybrief library_threading              | 566 | 974 | 2673
@subpage library_time                   | @copybrief library_time                   | 133 | 208 | 667
Common source fragments                    | Shared source fragments, not a library       | 1923 | 674 | -

LOC metric                         | Header | Source | Sum
:-----------------------------------|-------:|-------:|----:
Library source                      | 23550 | 57247 | 80797
Common source fragments             | 1923 | 674 | 2597

All LOC counts in the tables above exclude comments.






















![Dependency Graph](https://pagghiu.github.io/images/dependencies/SaneCppLibrariesDependencies.svg)

Some libraries have [C Bindings](@ref group_c_bindings):

Library                                     | Description
:-------------------------------------------|:-----------------------------------------------
@ref group_sc_hashing                       | @copybrief group_sc_hashing
