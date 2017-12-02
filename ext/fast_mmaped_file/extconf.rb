require 'mkmf'
$CFLAGS << ' -std=c99 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror'
CONFIG['warnflags'].slice!(/ -Wdeclaration-after-statement/)

VENDOR_DIR = File.join(File.expand_path(File.dirname(__FILE__)), '../../vendor/c')
$INCFLAGS << " -I#{VENDOR_DIR}/jsmn -I#{VENDOR_DIR}/hashmap/src"
$objs = %w[fast_mmaped_file.o file_parsing.o file_reading.o mmap.o rendering.o utils.o value_access.o]
$objs << "#{VENDOR_DIR}/jsmn/jsmn.o"
$objs << "#{VENDOR_DIR}/hashmap/src/hashmap.c"

dir_config('fast_mmaped_file')
create_makefile('fast_mmaped_file')
