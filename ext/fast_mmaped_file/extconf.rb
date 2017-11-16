require 'mkmf'
$CFLAGS << ' -Wall -Wextra -Werror'

extension_name = 'fast_mmaped_file'

dir_config(extension_name)
create_makefile(extension_name)
