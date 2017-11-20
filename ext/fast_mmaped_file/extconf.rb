require 'mkmf'
$CFLAGS << ' -std=c11 -Wall -Wextra -Werror'

CONFIG['warnflags'].slice!(/ -Wdeclaration-after-statement/)

extension_name = 'fast_mmaped_file'

dir_config(extension_name)
create_makefile(extension_name)
