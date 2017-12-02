require 'mkmf'
$CFLAGS << ' -std=c99 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror'
CONFIG['warnflags'].slice!(/ -Wdeclaration-after-statement/)

VENDOR_DIR = File.join(File.expand_path(File.dirname(__FILE__)), '../../vendor/c')
$INCFLAGS << " -I#{VENDOR_DIR}/jsmn -I#{VENDOR_DIR}/hashmap/src"

dir_config('fast_mmaped_file')
create_makefile('fast_mmaped_file')
