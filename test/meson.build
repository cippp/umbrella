test(
	'control',
	executable(
		'test-control',
		'test_control.c',
		dependencies: control_dep,
	),
)

# The compositor itself: it starts, answers on the channel and leaves when asked.
# It builds a renderer, so it is in the gpu suite like the wlroots tests that do.
sh = find_program('sh', native: true)
test(
	'smoke',
	sh,
	args: [
		files('smoke.sh'),
		fx_test_exe.full_path(),
		test_toplevel.full_path(),
	],
	suite: 'gpu',
)

# The first real scenario: two outputs, two windows, and a decoration that has
# to be in the right place in the pixels
python3 = find_program('python3', native: true)
test(
	'focus',
	python3,
	args: [
		files('focus.py'),
		fx_test_exe.full_path(),
		test_toplevel.full_path(),
	],
	suite: 'gpu',
)

