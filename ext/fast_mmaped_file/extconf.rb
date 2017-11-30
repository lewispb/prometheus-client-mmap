require 'mkmf'
$CFLAGS << ' -std=c99 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror'

CONFIG['warnflags'].slice!(/ -Wdeclaration-after-statement/)

dir_config('fast_mmaped_file')
create_makefile('fast_mmaped_file')
