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

